# The bit crusher

Everywhere else in this directory an artefact is a fault. Aliasing in the
granular sprayer is a bug; a staircase on the delay's wet path is a bug, and
`fx_delay1` averages its input specifically to avoid one. Here the artefacts
**are the effect**. Sample-rate reduction exists to alias, and amplitude
quantisation exists to add exactly the distortion every other block spends
cycles avoiding.

That inverts the usual job of a specification. For a filter it is enough to
say what must not happen. For a crusher, "it sounds wrong" and "it sounds
correct" are the same measurement with a different intent behind it, so this
document has to say **which artefacts are wanted, at what frequency, and at
what level** — and then say, separately and just as precisely, which ones are
still faults. A crusher that quantises asymmetrically is broken in exactly the
way a reverb is broken, and the player will describe it the same way: a thump
on every note.

This document says what the crusher **is**. The code is judged against this;
not the other way round. Where the code departs from it today, that is
recorded at the end and is not fixed here.

```
dsp/engine/fm1_rack.h          fx_crush1, fx_quant, fm1_crush_inc_q8,
                               fm1_crush_step, the cr_* fields
dsp/shared/fm1_crush_table.h   the 128 rates, Q16 increments, generated
scripts/gen_crush_table.py     the generator and the 200 Hz floor decision
dsp/engine/fm1_route.h         the control surface: MIX / RATE / BITS
firmware/firmware/src/ui.c     ui_srate, ui_bits -- what the screen prints
dsp/host/saw_probe.cc          the measurement harness section 3 is written for
dsp/tests/test_mix.cc          the four CRUSH assertions that exist today
```

---

## 1. The reference algorithm

### 1.1 Two axes, and why they are specified apart

A crusher is two independent degradations that happen to share a knob page:

- **BIT DEPTH** quantises the *amplitude* axis. It is memoryless, it is
  time-invariant, and what it produces is harmonic distortion of the input.
- **RATE** quantises the *time* axis. It is linear and periodically
  time-varying, and what it produces is images of the input at new
  frequencies.

They are different kinds of operation and they fail in different ways, so
every claim below belongs to one or the other and is measured with the other
one switched off. A test that moves both at once can only report that
something changed.

They do, however, **commute** in this structure, and that is worth stating
because it buys the per-sample cost. A sample-and-hold repeats a value; a
quantiser maps a value to a value. So

```
    hold(quantise(x))  ==  quantise(hold(x))
```

exactly, for every input, because the quantiser sees the same number either
way. The implementation is therefore free to quantise **at the latch**, which
costs one quantise per *hold period* rather than one per sample. At the
slowest rate that is one quantise in 220.

There is no published reference algorithm to cite here in the sense that
FILTER.md cites Simper and Zavalishin: a sample-and-hold and a uniform
quantiser are textbook objects, and the arithmetic below is derived from the
definitions rather than taken from anyone. The GPL-3.0 firmwares in
`references/` — Felucca, hortator and JIANT all ship crushers — were read for
their *control* decisions and are cited for that and nothing else; JIANT's
`eng_lofi.c` uses an integer `hold` counter, which is precisely the collapse
§1.4 rejects. Nothing in `dsp/` or in this document came from them. `dsp/` is
MIT and stays GPL-free (`docs/LICENSE_REGISTER.md`).

### 1.2 Axis one: amplitude quantisation

The quantiser is a **uniform mid-tread** ladder of step Δ:

```
    Q(x) = Δ * round(x / Δ)              levels at ... -2Δ, -Δ, 0, +Δ, +2Δ ...
```

For an N-bit word covering the range ±FS,

```
    Δ = 2 * FS / 2^N
```

and with this instrument's reference level `FS = 32768` (Q15 unity) that is
`Δ = 2^(16-N)` bus units. N = 16 gives Δ = 1, which is the bus's own
resolution, so **16 bits is a wire and not merely close to one**.

Three properties of that definition are load-bearing and each one is a
different bug if dropped:

- **Mid-tread, not mid-rise.** Mid-tread has a reproduction level *at zero*.
  Mid-rise (`levels at ±Δ/2, ±3Δ/2, ...`) has none, so silence in gives
  ±Δ/2 out — at 2 bits that is a ±0.25 FS square wave sitting under the
  patch whenever nothing is playing. **Zero in must be exactly zero out**
  (claim G2).
- **Round, never floor.** `x & ~(Δ-1)` is the obvious integer spelling and it
  is a quantiser whose output is on average Δ/2 **below** its input. At 2 bits
  that is −8192 bus units of DC: a quarter of full scale, a thump on every
  note, and a push into the limiter on one side only. This is the same lesson
  FILTER.md 1.7 records for the integrator shifts, and this file has now paid
  for it in two places.
- **Symmetric about zero.** `Q(-x) = -Q(x)` for every x that is not exactly
  on a tie, so the ladder adds no even-order asymmetry of its own. The
  remaining tie-breaking bias is +½ bus unit (§2.4), which is −96.3 dBFS and
  is the entire DC budget this block is allowed.

**The integer form, when Δ is a power of two.** One add and one mask, done
unsigned so the mask is defined on negatives; the add is what turns a floor
into a round:

```
    y = (int32_t)( ((uint32_t)(x + (Δ >> 1))) & ~(uint32_t)(Δ - 1) )
```

**The integer form, for a non-power-of-two Δ.** Nothing above requires Δ to be
a power of two — only the mask does, and a mask is not available for, say,
Δ = 3000. If fractional bit depth is ever wanted (§4.9 is the player report
that asks for it), the route that fits the engine's rules is a reciprocal
computed when the knob moves and a 64-bit *multiply* — never a divide — in the
loop:

```
    knob rate:   rΔ = (1 << 16) / Δ                     one 32-bit divide
    per sample:  q  = (int32_t)(((int64_t)(x + (Δ >> 1)) * rΔ) >> 16)
                 y  = q * Δ
```

`x` is bounded by `FM1_FX_CEIL = 8 * 32768`, so the product stays under 2^35
and the 64-bit multiply is the same one `fm1_tpt.h` already does per sample.
This is written down as *realisable*, not as required.

**What "N bits" is measured against.** Δ is an absolute step, so the number of
levels a signal occupies depends on how loud it is. The reference level is
**Q15 unity (32768), not the bus ceiling**, which means a signal at Q15 full
scale gets exactly 2^N levels and a hotter one gets more:

| Signal peak | BITS = 2 | BITS = 8 |
| --- | --- | --- |
| 0.125 (−18 dBFS) | **0.5 levels — silence** | 5.0 effective bits |
| 0.5 (−6 dBFS) | 1.0 effective bits | 7.0 effective bits |
| 1.0 (Q15 full scale) | **2.0 effective bits** | **8.0 effective bits** |
| 4.0 (four voices at full) | 4.0 effective bits | 10.0 effective bits |
| 8.0 (`FM1_FX_CEIL`) | 5.0 effective bits | 11.0 effective bits |

This is deliberate and it is what a real converter does: a converter has a
fixed step and clips at full scale, it does not rescale itself to the signal.
It is also the single most surprising thing about the block from a player's
side, and it generates two separate bug reports (§4.5, §4.6). **It is a
decision, so it is stated as one**, and the specification's job is to bound
it, not to hide it: the claim is that the step is constant (B5), not that the
character is.

### 1.3 Axis two: sample-rate reduction

A zero-order sample-and-hold. At a reduction factor M the output is

```
    y[n] = x[ M * floor(n / M) ]
```

evaluated at the original rate. The held value is a **point sample**, never an
average of the samples it skips. This is the opposite of the choice
`fx_delay1` makes — `d_in` accumulates and averages before writing its line
precisely so that running the line at fs/4 does not alias — and the reason is
the whole premise of the block: **the aliasing is the product.** An averaging
decimator is a crusher with a one-tap anti-alias filter bolted on, and it
sounds like a lowpass.

**The divisor is fractional, and it is driven by a phase accumulator.** Q16,
exactly like an oscillator:

```
    acc += inc;                      inc = 65536 / M, rounded
    if (acc >= 65536) {
        acc -= 65536;                KEEP THE REMAINDER
        hold = Q(x[n]);              latch, and quantise here (§1.1)
    }
    y[n] = hold;
```

Four invariants, and each is a failure if violated:

- **`1 <= inc <= 65536`.** `inc = 0` never crosses, so the block latches once
  and holds for ever — silence after the first sample. `inc > 65536` would
  need two latches in one sample, which the single subtract cannot express;
  since `acc < 65536` after every subtract, `acc + inc < 131072` and one
  subtract is provably enough while the bound holds.
- **The remainder is kept.** `acc = 0` instead of `acc -= 65536` quantises M
  to an integer. That is the collapse DRIFT and GLIDE were both caught doing
  (BUG_FAMILIES.md, bug family 3), and here it is severe: M = 1 would cover every
  rate above fs/2 and M = 2 a whole octave below it, so the **top half of the
  RATE knob would contain two distinct settings.**
- **The latch instants never drift.** With the remainder kept, the k-th latch
  lands within one sample of k·M for all k, and over any 65536 input samples
  there are **exactly `inc` latches**. This is exactly checkable (claim S4).
- **Hold lengths take exactly two values**, `floor(M)` and `ceil(M)`, in the
  Bresenham pattern the accumulator generates. Measured at knob 94
  (`inc = 16127`, M = 4.0637) over 65536 samples: **15099 holds of 4 samples
  and 1027 of 5**, and no other length.

### 1.4 Why a counter is not an alternative

"Hold for N samples, N = 1 + knob/8" is the obvious implementation and it is
wrong for a reason that has nothing to do with sound quality: it has no
resolution where the knob needs it. Integer N over a 0..127 knob gives
fs, fs/2, fs/3 … — the first three settings span two octaves, and everything
from fs/16 downward is crammed into the bottom of the travel while the top
sixty positions repeat a handful of rates. The accumulator costs one add and
one compare and gives 128 distinct rates.

The rate map itself is exponential for the same reason (`gen_crush_table.py`):
44.1 kHz down to 22 kHz is one octave of aliasing nobody can hear, while
400 Hz down to 200 Hz is the difference between a voice and a buzz. The range
stops at **200 Hz** because below that the hold period passes 220 samples and
the output is a square wave at the hold rate with the signal as its envelope —
a tone generator, not a degrader.

### 1.5 No dither, no filters — three deliberate absences

- **No dither.** Dither decorrelates the quantisation error from the signal,
  turning a pitched buzz into a hiss. That buzz is the effect (§2.2), so the
  default is undithered. If dither is ever added it gets a control and a
  specification of its own, because it is not free: TPDF dither of ±1 LSB
  raises the total error power from Δ²/12 to Δ²/4, which moves the floor from
  6.02N + 1.76 dB to **6.02N − 3.01 dB** below full scale. RPDF of ±Δ/2 costs
  3.01 dB and removes the error's dependence on the signal mean but not its
  noise modulation.
- **No anti-alias filter before the decimator.** It would remove the images,
  which are the product.
- **No reconstruction filter after the hold.** It would remove the staircase,
  which is the other half of the product — and it would not restore the top
  end the hold's rolloff removed (§2.3), because that energy is gone, not
  misplaced.

### 1.6 Fixed-point requirements

| Quantity | Format | Why this and not less |
| --- | --- | --- |
| `cr_acc`, `cr_inc` | Q16 unsigned | 65536 steps across the rate range; the 128-entry table's finest adjacent gap is 13 counts at the bottom, so Q16 resolves every knob step with room for the Q8 interpolation between them |
| `cr_step` (Δ) | int32, bus units | Δ = 2^(16−N) reaches 16384 at 2 bits; it is compared against a bus that reaches 262144 |
| `cr_hold[2]` | int32, bus units | holds a *bus* sample, not a Q15 one — a Q15 hold would clip the bus's 8.0 headroom at the latch |
| the quantiser add | int32 | `x + Δ/2` peaks at 262144 + 8192, which is comfortable |

**The quantiser's output may exceed the bus ceiling by Δ/2.** A sample at
`+FM1_FX_CEIL` rounds up to the next rung, 8192 counts above it at 2 bits
(+0.26 dB). It must either be clamped on the way out or the ceiling must be
documented as soft for this block; it must not be left to the next channel's
input clamp by accident (§5, gap 6).

### 1.7 The control surface

Three controls: **MIX** (slot 0, a crossfade), **RATE** (slot 1), **BITS**
(slot 2). The remaining thirteen slots are unused.

```
    RATE:  inc  = fm1_crush_inc[knob], interpolated in Q8 between entries
           200 Hz (knob 0, M = 220.66) .. 44100 Hz (knob 127, M = 1)
    BITS:  N    = 2 + (knob * 14) / 127          2 .. 16
           Δ    = 1 << (16 - N)
```

RATE is interpolated **within** the knob step, so fine editing moves the rate
rather than the byte; this is the same `_q8` shape `fm1_lfo_inc_q8` uses, and
it exists because a 128-entry table reached by a whole byte is a knob with 128
plateaus in it. BITS is not interpolated and cannot be: N is a count.

Both must print their real units. A bare 0..127 on a control whose entire
point is a sample rate tells the player nothing — and the printed number must
be **derived from the shipped increment**, not from the float that generated
it, or the screen and the effect drift apart.

---

## 2. Expected behaviour

Every claim is a number, and §3 says how to measure it. Throughout, `fs` is
the engine rate (44100 Hz), `M` the rate divisor, `fs_h = fs/M` the hold rate,
`N` the bit depth and `Δ = 2^(16−N)` the quantiser step in bus units. `FS`
means Q15 unity, 32768 bus units.

### 2.1 The identity

**Claim T1.** At **BITS = 16 and RATE = 127** the block is **bit-exact**:
`out[i] == in[i]` for every sample of a stereo block, for any input the bus can
carry, with no settling period.

This is the cheapest claim here and the most expensive to get wrong. A
degrader whose "off" position still drops one sample in sixty thousand is a
fault that gets blamed on the oscillator six months later, and it is one
rounded table entry away at all times — which is why `gen_crush_table.py`
forces the top entry to exactly 65536 rather than letting the exponential
round there.

**Claim T2.** The identity must be reachable **from the knob**, not only from
the internal state: knob 127 on both controls must produce it.

### 2.2 Quantisation: where the noise actually goes

**Claim B1 (the floor).** The total quantisation error power of an N-bit
mid-tread quantiser, driven by a signal that traverses many steps, is Δ²/12,
which places it

```
    SNR = 6.0206 * N + 1.7609   dB   below a full-scale sine
```

| N | Δ (bus units) | floor below FS sine | N | Δ | floor |
| --- | --- | --- | --- | --- | --- |
| 1 | 32768 | **−7.78 dB** | 9 | 128 | **−55.95 dB** |
| 2 | 16384 | **−13.80 dB** | 10 | 64 | **−61.97 dB** |
| 3 | 8192 | **−19.82 dB** | 11 | 32 | **−67.99 dB** |
| 4 | 4096 | **−25.84 dB** | 12 | 16 | **−74.01 dB** |
| 5 | 2048 | **−31.86 dB** | 13 | 8 | **−80.03 dB** |
| 6 | 1024 | **−37.88 dB** | 14 | 4 | **−86.05 dB** |
| 7 | 512 | **−43.91 dB** | 15 | 2 | **−92.07 dB** |
| 8 | 256 | **−49.93 dB** | 16 | 1 | **exactly 0** |

N = 1 is listed because the formula is the claim; the knob starts at 2. N = 16
is not an approximation of −98.09 dB — the error is identically zero, because
Δ = 1 and the bus is already integer.

Tolerance **±1.0 dB for N = 2…13**, **±2.5 dB for N = 14, 15**, exact for
N = 16. The band widens at the top because the *input* is itself granular at
one bus unit, so the continuous-error model stops applying: the exact discrete
variance is `(Δ² − 1)/12`, which differs from Δ²/12 by 0.6 dB at Δ = 4 and
2.5 dB at Δ = 2.

**Claim B2 (it is not a noise floor).** With a periodic input the
quantisation error is **entirely correlated with the signal**: the quantiser
is memoryless and time-invariant, so a periodic input produces a periodic
output, and the error's spectrum is a **line spectrum on multiples of f₀** —
not white, not spread, and not reducible by averaging. Measured with the §3
saw at 4 bits: **99.993 % of the error energy sits exactly on multiples of f₀,
and the largest off-harmonic bin is 1.0 × 10⁻¹³ bus units.**

This is what the player hears as a buzz that tracks the note rather than a
hiss sitting behind it, and it is the intended character of the effect. It is
also the reason §3.4 exists, because it means **the error lands on precisely
the bins a saw probe reads the signal in**.

The error is approximately white only when the input is not periodic over the
analysis frame *and* changes by more than a step between samples. Both
conditions fail for a held note on a digital oscillator, which is the normal
case for this instrument.

**Claim B3 (dither, if it is ever added).** TPDF dither of ±1 LSB must move
the floor to **6.02N − 3.01 dB** and reduce the on-harmonic error energy to
below 1 % of the total. Anything calling itself dither that does not do both
is a noise generator.

**Claim B4 (the silence threshold).** A signal whose peak is below Δ/2
quantises to **exactly zero**. Relative to Q15 full scale that threshold is

```
    peak < 2^(15-N)     i.e.    more than  6.0206 * N  dB below FS
```

−12.04 dBFS at 2 bits, −24.08 at 4, −48.17 at 8. Verified: a 440 Hz sine at
−18 dBFS through BITS = 2 is identically zero; at −30 dBFS through BITS = 4 it
is identically zero. This is correct behaviour and it is §4.5's bug report.

**Claim B5 (the step is constant).** Δ depends on BITS alone. It must **not**
be scaled by the input level, by a running peak estimate, or by anything else.
A level-tracking step is an automatic gain control wearing a character
control's name, and it makes the block impossible to measure: every harmonic
reading would depend on the drive.

### 2.3 Sample and hold: images, and the rolloff nobody accounts for

A zero-order hold of M samples has the transfer function

```
                   | sin(pi * f * M / fs) |
    D(f, M)  =     | -------------------- |              THE DIRICHLET KERNEL
                   |  M * sin(pi * f / fs)|
```

and the output spectrum is that envelope applied to the sum of all images:

```
    Y(f) = D(f, M) * SUM_k  X(f - k * fs_h)
```

**The envelope is a function of the OUTPUT frequency.** Every contribution
landing in a given bin — the baseband partial, the image from above, the alias
from below — is weighted by the same D at that bin. That one fact makes the
whole spectrum predictable in closed form:

```
    level of any line, in dB  =  level of its source partial  +  D(f_line, M)
```

**Claim S1 (the rolloff).** The baseband gain at frequency f shall equal
`D(f, M)` within **±0.25 dB**, at every M, with the continuous `sinc(f/fs_h)`
used only as a sanity check and never as the reference:

| f / fs_h | M = 2 | M = 4 | M = 8 | M = 16 | sinc (M → ∞) |
| --- | --- | --- | --- | --- | --- |
| 0.10 | −0.108 | −0.134 | −0.141 | −0.143 | −0.143 |
| 0.25 | −0.688 | −0.856 | −0.898 | −0.909 | −0.912 |
| **0.50** (the new Nyquist) | **−3.010** | **−3.698** | **−3.867** | **−3.908** | **−3.922** |
| 0.75 | −8.343 | −9.946 | −10.329 | −10.423 | −10.455 |
| 0.90 | −16.11 | −18.49 | −19.05 | −19.18 | −19.23 |
| **1.00** (the hold rate) | null | null | null | null | null |
| 1.4303 (first sidelobe peak) | — | −11.35 | −12.80 | −13.15 | **−13.26** |
| 1.50 | — | −11.35 | −12.96 | −13.34 | −13.47 |

Only `f/fs_h <= M/2` is inside the audio band, which is why the M = 2 column
stops at 1.00.

This is the same shape of argument FILTER.md 2.3 makes about the warped ratio:
**the analogue formula is close and the digital one is exact**, and the
difference is not a rounding error. At M = 2 the continuous sinc is **0.91 dB
wrong** at the new Nyquist and **3.1 dB wrong** by `f = 0.9 * fs_h`, both of
them inside the audio band; even at M = 4 it is 0.22 dB out at the new
Nyquist. A test written against sinc fails a correct crusher at low M.
Measured against the Dirichlet kernel across every populated bin of the §3
frame, the worst deviation is **0.003 dB**.

Two consequences the knob does not advertise:

- The baseband is already **3.0 to 3.9 dB down at the new Nyquist** before any
  aliasing is considered. At M = 4 that is 5512 Hz.
- Above the new Nyquist the rolloff keeps going while the *aliases* of those
  partials land at low frequencies where D ≈ 1 and are **not** attenuated. At
  M = 8, a 10 kHz partial passes at −20 dB and its alias at 1025 Hz passes at
  −0.5 dB. The top end does not become noise; it moves downward and leaves.
  That is §4.4.

**Claim S2 (the images are where they are predicted).** Every line in the
output is at `|k * fs_h ± n * f0|` for integer k and some source harmonic n,
folded about fs/2, at the level S1's envelope gives it. **No other bin may
contain energy above −80 dBFS.** In particular there must be no energy at a
frequency that is not reachable by that formula; anything there was invented
by overflow, by a wrapping accumulator, or by an asymmetric quantiser.

**Claim S3 (unity at DC).** `D(0, M) = 1` for every M, so a constant input is
passed through **unchanged, exactly**, at every rate, once the first latch has
happened. The hold has no gain of its own and none may be inserted.

**Claim S4 (the latch pattern).** For any `inc`:

- over any 65536 consecutive input samples there are exactly `inc` latches;
- every interval between latches is `floor(65536/inc)` or `ceil(65536/inc)`
  and no other value;
- the k-th latch is within one sample of `k * 65536 / inc` for all k, with no
  cumulative drift.

**Claim S5 (the jitter floor at fractional M).** At a non-integer M the hold
pattern is not M-periodic, so the image lines broaden into a dense structure
around their ideal positions. That spread is **wanted** — it is what stops
every crusher setting sounding like a ring modulator — but it is bounded:

| Setting | M | power off the exact-M image grid | fundamental |
| --- | --- | --- | --- |
| `inc` = 16384 | 4.0000 | **0.000 %** | −5.251 dBpk |
| knob 94, `inc` = 16127 | 4.0637 | **4.49 %** | −5.252 dBpk |
| `inc` = 32768 | 2.0000 | **0.000 %** | −5.251 dBpk |
| knob 110, `inc` = 31827 | 2.0591 | **1.69 %** | — |

The fundamental is untouched to **0.001 dB**: the jitter redistributes image
energy, it does not take any from the signal. Require the off-grid fraction to
stay **below 8 %** at any knob position, and **below 0.01 %** whenever `inc`
divides 65536 exactly.

### 2.4 Gain and DC

These two claims are the ones that make the block safe to leave in a patch,
and they are the ones every "character" effect in this instrument has
historically failed. The reverb lost 13 dB across its DECAY knob because
nothing said the level had to hold across it.

**Claim G1 (no DC).** With a zero-mean input, `mean(out) − mean(in)` shall be
within **±16 bus units (−66 dBFS)** at every bit depth and every rate.

The structural budget is much tighter than the tolerance: a mid-tread
round-half-up has a mean error of exactly **+½ bus unit (−96.3 dBFS)**,
independent of N. The tolerance is loose only because the input's own
distribution modulo Δ is not uniform — measured worst case across N = 2…16
with the §3 saw is **+1.74 bus units (−85.5 dBFS)**, at N = 8.

What the claim is really guarding is three orders of magnitude away: a
floor-to-multiple quantiser gives **−Δ/2 = −8192 units = −12 dBFS of DC at
2 bits**, and a mid-rise ladder gives +Δ/2 on silence.

**Claim G2 (zero in, zero out).** With an all-zero input the output shall be
**exactly zero** at every BITS and every RATE, for at least 10 seconds. Not
"below the noise floor" — zero.

**Claim G3 (BITS is not a level control).** Changing BITS shall not change the
level:

- at **N ≥ 8**, the level of every harmonic shall be within **±0.10 dB** of
  its level at N = 16 (at N = 8 the largest error line is 61.6 dB down, so it
  cannot move a harmonic further than that);
- at **N < 8**, where the error lands on the harmonics themselves (B2), the
  claim falls back to total power, which shall be within **+0.30 / −0.05 dB**
  of the input's at every N.

The asymmetric band is not sloppiness. Quantisation can only *add* power on
balance, and measured it adds **+0.156 dB at 2 bits, +0.124 at 3, +0.071 at 4
and under 0.03 dB from 5 up**. A crusher that *loses* level as BITS falls has
a makeup gain in it, or is clipping.

**Claim G4 (RATE is not a level control either).** The gain at any frequency
well below the hold rate shall be **0.00 dB ± 0.10** — concretely, `D(f, M)`,
which is −0.010 dB for a 300 Hz fundamental at M = 4. Any loss beyond the
Dirichlet envelope is a fault, and any *gain* at all is an overflow.

### 2.5 The artefacts that are still faults

Stated explicitly, because this is the block where the list cannot be inferred:

| Wanted | Not wanted |
| --- | --- |
| Images at `k*fs_h ± n*f0`, including below f₀ | Energy at any other frequency |
| A line spectrum of harmonic distortion at low N | A DC shift, at any N |
| The Dirichlet rolloff | A level change that is not the Dirichlet rolloff |
| A staircase output | A staircase whose first step depends on when the effect was switched on |
| A sound that changes character with level (B5, §1.2) | A sound that changes *level* with BITS or RATE |
| A hold rate that is fixed in Hz | A hold rate that moves with the note |

And one rule from the README is **suspended here and only here**: *"a linear
block cannot create energy below its input band."* A decimator is linear and
time-varying, and it creates energy below the fundamental on purpose — at
M = 4 with a 300 Hz saw there are lines at **75 Hz and 225 Hz**, from the
aliases of harmonics 37 and 36. Those two bins are enumerated in §3.3 and
their levels are claimed. Any *other* sub-fundamental line is still a fault.

---

## 3. The acceptance test

The saw is the ideal excitation for this block, more so than for any other in
this directory. Harmonic n is at amplitude exactly 1/n, so after decimation
**every image frequency and every image level can be computed in advance** and
checked for by name: the image of harmonic n sits at `|k*fs_h ± n*f0|` at a
level of `20*log10(1/n) + D(f_image, M)` dB relative to the saw's own
fundamental. Nothing is estimated. A single-sine probe would show the images
too and would show nothing about whether their *relative* levels follow the
envelope, which is the claim that distinguishes a correct hold from a hold
with a gain error in it.

`dsp/host/saw_probe.cc` implements the harness; everything below is written to
be implementable from this text alone.

### 3.1 The excitation, and the extra rule this block adds

Rules 1, 3 and 4 of the house standard (README, §3.1 of FILTER.md) apply
unchanged: additive generation summed to `0.45*fs`, settle before measuring,
and self-check against a pass-through first. Rule 2 — a whole number of signal
periods in the analysis window — is **necessary but no longer sufficient**.

**The window must also contain a whole number of HOLD periods.** The
decimator introduces a second periodicity, and if `W` is not a multiple of the
latch pattern's period then every image line leaks across the whole spectrum
and the sub-fundamental bins in §3.3 — which are 36 dB down — vanish into the
skirt of the fundamental. The latch pattern repeats every

```
    P = 65536 / gcd(inc, 65536)     input samples
```

which is 65536 for most increments and smaller only when `inc` is even. So:

- For the exact-M frames, choose `inc` a power of two; `P = M`, and any W
  divisible by M works.
- For the fractional-rate frames, use **W = 65536 exactly**. P divides 65536
  for every possible `inc`, so the whole output is periodic in that window and
  there is no leakage at any rate. f₀ is then constrained to a multiple of
  `fs/65536 = 0.672913 Hz`.

This rule is cheap to satisfy and expensive to discover: the §2.5 sub-
fundamental claim is unmeasurable without it.

### 3.2 The frames

| Frame | W | f₀ | M | `inc` | fs_h | Line grid | Use |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **A** (primary) | 44100 | **300.00 Hz** | 4 | 16384 | 11025 Hz | 75 Hz | images, rolloff, the §3.3 table |
| **B** (low M) | 44100 | 300.00 Hz | 2 | 32768 | 22050 Hz | 150 Hz | the Dirichlet-vs-sinc split, where it is 0.91 dB |
| **C** (fractional) | 65536 | 300.1190 Hz | 4.0637 | 16127 (knob 94) | 10852 Hz | — | S4, S5 |
| **D** (quantiser) | 44100 | 300.00 Hz | 1 | 65536 | — | 300 Hz | B1…B4, G1, G3 |

Frame A is the one to read first: `W = 44100` gives **exactly 1 Hz bins**,
147 whole signal periods and 11025 whole hold periods, so every line in §3.3
is a named integer bin with no window function and no correction factor. The
saw runs to harmonic 66 (`0.45*fs/f0`), peak-normalised to **0.95 FS = 31129**
bus units.

f₀ must not divide fs_h. At f₀ = 441 Hz and M = 4, `fs_h/f0 = 25` exactly,
every image lands back on the harmonic grid, and the test cannot tell an image
from a partial. 300 Hz gives `fs_h/f0 = 36.75`, so the images sit on the
quarter-offsets and are individually readable. **Choosing the fundamental is
part of the test, not a detail of it.**

### 3.3 The bins to expect — Frame A, stated in advance

Levels are dB relative to the saw's peak (31129 bus units). "Source" is the
harmonic and the image order `k` that produces the line. Every number below
was predicted from §2.3 and then measured; the measured and predicted columns
agree to **0.003 dB or better at every bin**.

| Bin | Source | Level | What it is |
| --- | --- | --- | --- |
| **75 Hz** | h37, k = −1 | **−36.54** | alias of 11100 Hz — *below the fundamental, on purpose* |
| **225 Hz** | h36, k = +1 | **−36.31** | alias of 10800 Hz — likewise |
| **300 Hz** | h1 | **−5.19** | the fundamental, D = −0.010 dB |
| **600 Hz** | h2 | **−11.24** | D = −0.040 |
| **900 Hz** | h3 | **−14.81** | D = −0.089 |
| **1200 Hz** | h4 | **−17.38** | D = −0.159 |
| **1500 Hz** | h5 | **−19.41** | D = −0.250 |
| **2400 Hz** | h8 | **−23.89** | D = −0.646 |
| **3000 Hz** | h10 | **−26.20** | D = −1.019 |
| **5325 Hz** | h19, k = +1 | **−34.18** | first alias landing inside the baseband |
| **5700 Hz** | h19 | **−34.74** | first partial above the new Nyquist, D = −3.985 |
| **10425 Hz** | h2, k = +1 | **−35.23** | lower image of h2, D = −24.03 |
| **10725 Hz** | h1, k = +1 | **−35.39** | lower image of h1, D = −30.21 |
| **11025 Hz** | — | **empty** | the Dirichlet null sits exactly on fs_h |
| **11325 Hz** | h1, k = +1 | **−35.77** | upper image of h1 |
| **11625 Hz** | h2, k = +1 | **−35.97** | upper image of h2 |
| **21750 Hz** | h1, k = +2 | **−38.59** | second-order image |

Note the shape of it: the first image pair **straddles a null**, so the images
nearest the hold rate are the *weakest*, not the strongest, and the loudest
image energy is the aliased high harmonics down at 225 Hz and 5325 Hz. A test
that only looks near fs_h concludes the decimator is almost transparent.

All content lies on the 75 Hz grid (`gcd(f0, fs_h)`). **Every bin off that
grid must read below −80 dBFS** (claim S2).

### 3.4 Measuring a quantiser, which is not measuring a filter

B2 says the quantisation error is a line spectrum on multiples of f₀. The saw
probe reads the signal on multiples of f₀. They are the same bins, so **the
per-harmonic reading is signal plus error and cannot be separated by looking
harder.** Three consequences, and the test must use all three:

1. **The floor claim (B1) is measured in the time domain, not the frequency
   domain.** Take `e[i] = out[i] − in[i]` sample-aligned at full rate with
   RATE = 127, and compare `rms(e)` against `Δ/sqrt(12)`. This is exact, it
   needs no DFT, and it validates the step size and the absence of DC at the
   same time: `mean(e)` is G1.
2. **The level claim (G3) is split at N = 8**, as §2.4 states, because that is
   where the largest error line (−61.6 dBFS) drops below the ±0.10 dB a
   harmonic reading is allowed to move.
3. **The spectral claims (S1, S2) are measured at BITS = 16**, where the error
   is identically zero and the saw probe's reading is the decimator and
   nothing else.

The reverse pairing — rate claims at low bit depth, bit claims at low rate —
measures the product of two things and attributes it to whichever was being
adjusted. It is how the reverb's limiter came to be reported as a level.

Also, from the house standard and worth repeating because this block makes it
tempting: **read per harmonic, never total energy**, except where the claim is
explicitly about total energy (G3 at low N). A 300 Hz saw keeps nearly all its
energy in the first few harmonics and its total RMS barely moves however the
crusher is set.

### 3.5 Pass / fail

Every test runs the full knob (0…127, step 1; step 4 for the fast run) unless
stated, and **fails on any single position**.

| # | Claim | Procedure | Pass |
| --- | --- | --- | --- |
| **A1** | T1 identity | BITS 127, RATE 127, one block of arbitrary stereo audio, both the per-sample and the block path | `out[i] == in[i]` for **every** sample, both paths |
| **A2** | T2 reachable | the same, driven through `fx_chan_set_p1/p2` from the knob bytes | identical to A1 |
| **A3** | B1 floor | frame D, `rms(out − in)` vs `Δ/sqrt(12)`, N = 2…16 | within **±1.0 dB** (N ≤ 13), **±2.5 dB** (N = 14, 15), **exactly 0** at N = 16 |
| **A4** | B2 correlation | frame D at N = 4; DFT of `out − in`; sum the bins on multiples of f₀ | **≥ 99 %** of error power on the harmonic grid |
| **A5** | B4 silence | sine at −6.02·N − 3 dBFS peak into each N | output **identically zero**; and at −6.02·N + 3 dBFS, **not** zero |
| **A6** | B5 constant step | A3 repeated at input peaks of 0.1, 1.0 and 4.0 FS | `rms(out − in)` the same to **±0.5 dB** at all three |
| **A7** | S1 rolloff | frames A and B at BITS = 16, per harmonic vs `D(f, M)` | within **±0.25 dB** at every harmonic below fs_h |
| **A8** | S1 exactness | A7 scored against `sinc(f/fs_h)` as well | the Dirichlet residual must be **smaller**; frame B shows 0.91 dB at the new Nyquist |
| **A9** | S2 images | frame A, the §3.3 table bin by bin | each named bin within **±0.3 dB**; every off-grid bin below **−80 dBFS** |
| **A10** | S3 DC gain | a constant input of +12345 bus units, every RATE | after the first latch, `out == 12345` **exactly**, for 10 s |
| **A11** | S4 latch pattern | every `inc` in the table, and each knob position at Q8 fractions 0, 64, 128, 192; count latches and intervals over 65536 samples | exactly `inc` latches; intervals take exactly **two** adjacent values; no drift |
| **A12** | S5 jitter floor | frame C vs frame A | off-grid power **< 8 %** at any knob, **< 0.01 %** when `inc` divides 65536 |
| **A13** | G1 DC | `mean(out − in)`, every N, every RATE, zero-mean input | within **±16 bus units** |
| **A14** | G2 zero | all-zero input, 10 s, every N and RATE | output **exactly zero** |
| **A15** | G3 level | per harmonic vs N = 16 at N ≥ 8; total power vs input at N < 8 | **±0.10 dB** (N ≥ 8); **+0.30 / −0.05 dB** (N < 8) |
| **A16** | G4 level vs rate | fundamental level, RATE 0…127, BITS 16 | matches `D(f0, M)` within **±0.10 dB**; never above 0.00 dB |

A11's Q8 fractions matter: the rate is interpolated inside the knob step, so
the increments the engine actually runs at are not only the 128 table entries.

**The exact-M frames are not reachable from the knob** (§5, gap 2). The
harness must write `cr_inc = 65536 / M` directly for A7, A8 and A9, and must
say so in its output rather than pretending it set a knob.

---

## 4. Known failure modes

Each written as the **symptom a player reports**, because that is the form the
bug arrives in and the spec has to connect the two ends.

### 4.1 "It goes quiet for a moment when I switch it on."

> *"Every time I bring the crusher in there's a little dropout first, then it
> starts working."*

A sample-and-hold outputs its **held** value, and at the slowest rate it does
so for 220 samples before the first latch. If the accumulator starts at zero
and the hold starts at zero, the block emits **5 ms of silence** at every
switch-on. If the hold is instead left over from the last time the channel ran
— a stale value from a different patch — it emits 5 ms of a constant, which is
a click at both ends.

The fix is one line and it is a *priming*, not a reset: start the accumulator
one count below the wrap so the **first sample latches**.

**Test:** A1 covers it at full rate; the real test is that `out[0]` equals
`Q(in[0])` at **every** rate, not just at 127.

### 4.2 "The crush sounds different depending on which note I play."

> *"It's great on the low notes and it turns into a ring modulator up top."*

Correct, and this one is the effect rather than a fault — but it has a fault
hiding next to it, which is why it is written down. The hold rate is fixed in
hertz and the partials are not, so the interval between a partial and its
image changes with every note:

| f₀ | first image pair (M = 4) | nearest alias |
| --- | --- | --- |
| 110 Hz | 10915 / 11135 Hz | h100 at 25 Hz |
| 220 Hz | 10805 / 11245 Hz | h50 at 25 Hz |
| 329.63 Hz (E4) | 10695 / 11355 Hz | h33 at 147.2 Hz |

When `fs_h / f0` happens to be an integer the images land back on the harmonic
grid and the effect sounds consonant; a semitone away it is inharmonic. That
is a crusher.

The **fault** version is a rate that is not fixed in hertz: a divisor derived
from the note, a table indexed in anything but absolute frequency, or a rate
table generated for one sample rate and shipped at another. Then the same
knob position is a different ratio on every note or every build, and no
measurement of it reproduces.

**Test:** A16 at three fundamentals. The *gain* must be the same function of
frequency at each; only the image positions may move.

### 4.3 "There's a click every time I turn the knob."

> *"Automating RATE sounds like a stepped filter — it ticks on every move."*

Three separate mechanisms, all of which produce the same report:

- **A rate change that resets the accumulator.** The phase jumps, a latch
  happens early or late, and the staircase gets one step of the wrong length.
  Keeping the remainder (§1.3) makes a rate change free: the accumulator is
  already mid-period and simply advances at a new speed.
- **A bit-depth change that rescales the held value.** If the held sample is
  stored in units of Δ rather than in bus units, changing Δ moves the output
  by the ratio of the two steps — at the slowest rate, instantly, by up to
  48 dB.
- **A counter-based hold that restarts its count.** The §1.4 implementation
  has no remainder to keep and no choice but to restart.

**Test:** sweep RATE 0 → 127 and BITS 0 → 127 over 2 seconds with a steady
sine in, and require **no sample-to-sample jump larger than the current Δ plus
the input's own largest step**. There is no such test today.

### 4.4 "It loses the top end."

> *"Even at the gentlest setting it sounds like someone put a blanket over
> it, and the EQ can't get it back."*

The Dirichlet rolloff (§2.3), which is invisible until someone writes it down
because it is not a filter anyone configured. The hold is **−3.0 to −3.9 dB at
the new Nyquist** and falls away steeply above that, while the aliases of the
partials it is attenuating arrive at low frequencies essentially unattenuated.
The player loses air and gains mud, in the same gesture, from one control.

It reaches surprisingly far up the knob, because M > 1 the moment RATE leaves
127:

| Knob | M | h20 (6 kHz) | h40 (12 kHz) | h60 (18 kHz) |
| --- | --- | --- | --- | --- |
| 127 | 1.000 | 0.000 | 0.000 | 0.000 |
| 126 | 1.043 | −0.115 | −0.408 | −0.669 |
| 124 | 1.136 | −0.323 | −1.163 | −2.077 |
| 120 | 1.346 | −0.618 | −2.472 | −5.183 |
| 112 | 1.891 | −0.822 | −3.648 | −10.75 |

Nothing is wrong in that table. It is recorded so that nobody "fixes" it, and
so that nobody attributes it to the filter in the next channel.

**Test:** A7 and A16. The rolloff passes when it **matches** D, not when it is
small.

### 4.5 "The effect cuts out when I play softly."

> *"At low BITS it works on chords and does nothing on quiet passages — it
> just goes silent."*

Claim B4: anything whose peak is below Δ/2 quantises to exactly zero, and at
2 bits that is everything more than 12 dB below Q15 full scale. The release
tail of a note crosses that threshold on the way down and the note **ends
abruptly** rather than decaying.

This is intrinsic to a fixed-step quantiser and a real converter does it too.
It is in this list because it is the most common bug report a crusher
generates, and the only wrong response to it is to make Δ track the level
(which B5 forbids).

**Test:** A5. It asserts the threshold is where the arithmetic says, which is
what turns a bug report into a known behaviour.

### 4.6 "It gets cleaner the louder I play."

> *"Hold one note and it's filthy. Hold four and the crush almost
> disappears."*

The same mechanism from the other end (§1.2). The step is absolute and the bus
carries 8.0, so a signal at the bus ceiling occupies **32 levels at BITS = 2**
where a signal at Q15 unity occupies 4 — five effective bits instead of two.
Four voices at full level are 12 dB hotter than one.

Deliberate, and worth re-stating that the alternative is worse: a step that
tracks the input is an AGC, it makes every measurement in §3 depend on the
drive, and it means the effect sounds identical at all levels, which is not
what a converter does.

**Test:** A6 asserts the step is constant across a 32:1 range of drive. It is
the test that *confirms* this behaviour rather than removing it.

### 4.7 "There's a rumble under the note that wasn't in the sound."

> *"Something low and buzzy appears that isn't the note and isn't an
> octave."*

The aliases of the high harmonics, landing below the fundamental: at M = 4
with a 300 Hz saw, lines at **75 Hz and 225 Hz** at −36.5 dB (§3.3). The
README's rule that a linear block cannot create energy below its input band is
suspended here (§2.5) — but only for the frequencies the formula names.

The distinguishing test is arithmetic, not listening: compute
`|k*fs_h ± n*f0|` for every k and n and check that the line is in the set. A
sub-fundamental line that is **not** in the set is a real fault and the likely
causes are the usual ones — a wrapping accumulator, an asymmetric quantiser,
or DC.

**Test:** A9's off-grid requirement.

### 4.8 "The buzz sounds like it's playing a note, not like noise."

> *"I expected hiss and I got a second, horrible instrument."*

Claim B2: with a periodic input the quantisation error is a line spectrum on
multiples of f₀ — 99.993 % of it, measured. That is the character of a bit
crusher and it is the reason the block exists.

It is in this list for the test engineer rather than the player. Someone who
expects a noise floor will look for a raised baseline between the harmonics,
find the bins there empty at 10⁻¹³, conclude the quantiser is not working, and
"fix" a block that is exactly right. The floor is real; it is just folded onto
the harmonics (§3.4).

### 4.9 "The BITS knob does nothing for eight clicks and then jumps."

> *"And the only clean setting is the very last click — one past it is
> already gritty."*

N is a count, so 128 knob positions map onto 15 values: nine or ten positions
per bit. Worse at the top, where **N = 16 is reached at exactly one knob
position (127)** and position 126 is already 15 bits. The transparent setting
is one click wide and sits against a wall.

The plateaus are intrinsic to an integer bit depth and the fix, if one is
wanted, is fractional depth via the reciprocal route in §1.2 — a continuous Δ
rather than a continuous N. The one-click transparency is a *mapping* choice
and could be widened by reserving the top few positions for N = 16.

**Test:** none exists. The claim to add is that each of the 15 bit depths is
reachable, that the mapping is monotonic, and that N = 16 is reachable from
the knob (A2).

---

## 5. Current implementation: known gaps

Measured 2026-10-27 against `dsp/engine/fm1_rack.h` (`fx_crush1`, `fx_quant`,
`fm1_crush_inc_q8`, `fm1_crush_step`, the `cr_*` fields) and
`dsp/shared/fm1_crush_table.h` at 44.1 kHz. **These are recorded, not fixed.**

What already holds, and holds well. The structure is right: the phase
accumulator is the fractional-rate design §1.3 specifies, with the remainder
kept (`cr_acc &= 0xFFFF`), and the latch pattern passes A11 as written — over
65536 samples at knob 94 it latches exactly 16127 times with intervals of only
4 and 5 samples. `fx_quant` is mid-tread with the half-step offset, so A13
passes with **+1.74 bus units (−85.5 dBFS)** worst case against a ±16
tolerance. The identity passes **bit-exactly** at 127/127 on both the
per-sample and the block path, and `gen_crush_table.py` pins the top increment
to exactly 65536 rather than trusting the exponential to round there. Both
paths call the same `fx_crush1`, so the drift that needed `fx_equiv.cc` for
the chorus cannot happen here. The quantise happens **at the latch**, which is
the cheap half of the commutation in §1.1.

| # | Gap | Measured | Claim |
| --- | --- | --- | --- |
| 1 | **Nothing measures this block spectrally.** `saw_probe.cc` is wired to the voice filter only; the four assertions in `test_mix.cc` cover the identity, the hold length, the mask and path equivalence. Not one of A3–A12 or A15–A16 exists, so every number in §2 is currently a prediction with no regression behind it. In the README's vocabulary: **A1/A2 enforced; A3, A11 and A13 enforced in a weakened form — a multiples-of-the-step check standing in for the error RMS, a three-value range check standing in for the latch census, and A13 at a tolerance 128× the claim (gap 7); the remaining eleven absent.** | 4 assertions vs 16 claims | **all** |
| 2 | **No knob position is an exact integer divisor except 127.** Of the 128 table increments, only `inc = 65536` (M = 1) divides 65536 evenly; the nearest to M = 2 are 31827 and 33208, to M = 4 are 16127 and 16827, to M = 8 are 8172 and 8527. Q8 interpolation does not close it either — the two increments bracketing 32768 interpolate to 32765 and 32770. **Every audible rate therefore jitters**, which is intended (S5) and also means the exact-M frames in §3.2 are harness-only. | off-grid power 4.49 % at knob 94, 1.69 % at knob 110 | **S5 / A12** |
| 3 | **The quantiser is referenced to Q15 while the bus carries 8.0, and nothing says so on the panel.** BITS = 2 is 2 bits at Q15 unity and **5 bits at `FM1_FX_CEIL`**; the screen prints "2b" at both. This is the §1.2 decision and it is defensible, but it is undocumented in the code — the comment above `fm1_crush_step` says only "a hot bus gets MORE levels out of the same word length", which states the mechanism and not its 3-bit size. | 4.00 levels at peak 32768, 32.00 at peak 262144 | **B5 / §4.6** |
| 4 | **`ui_bits` is a second copy of the bit-count arithmetic, under a comment claiming it is not.** The comment reads "The same expression the engine quantises with -- `fm1_crush_step()` turns this count into the step -- rather than a second copy of the arithmetic that could drift from it", and the line below it is `2 + (knob * 14) / 127`, which is a second copy of exactly that expression. `fm1_crush_step` does not expose the count, so there is nothing to call. The two agree today. | `ui.c:449`, `fm1_rack.h:933` | — |
| 5 | **`ui_srate` prints the table entry, ignoring the Q8 fraction the engine runs at.** `fm1_crush_hz[knob & 127]` is indexed by the whole byte while `cr_inc` comes from `fm1_crush_inc_q8(p1_q8)`. Fine-editing RATE moves the rate and not the number on the screen — the same fine-edit/display split FILTER.md records for cutoff, in a control whose only purpose is to display a frequency. | up to one table step, 2…1834 Hz depending on position | **§1.7** |
| 6 | **The quantiser's output is never clamped and may exceed `FM1_FX_CEIL`.** `fx_quant` rounds up, so an input at the ceiling returns `262144 + Δ/2` — 270336 at 2 bits, 0.26 dB above the bus's stated maximum. `fx_chan_block` and `fx_chan_tick` write the wet value out unclamped, and `fx_deposit`'s `DEST_OUT` path adds it to the master without a clamp. The overshoot is small and bounded and has not been heard; it is the only place a channel can hand the bus a value outside its documented range. | +8192 bus units worst case at BITS = 2 | **§1.6** |
| 7 | **The DC tolerance in `test_mix.cc` is three orders of magnitude too loose to be the claim it names.** The assertion allows a mean error of ±2048 bus units — **−24 dBFS of DC** — on a test labelled "CRUSH adds no DC". It would pass a quantiser with an eighth of a step of offset at 2 bits. It does catch the blunder it was written for (a floored quantiser parks the block at −8192) and nothing else. | tolerance ±2048 vs measured +1.74, structural budget +0.5 | **G1 / A13** |
| 8 | **The hold is not requantised when BITS changes.** `fx_chan_set_p2_q8` updates `cr_step` but leaves `cr_hold`, so a bit-depth change takes effect at the next latch — up to **220 samples (5.0 ms)** later at the slowest rate. Inaudible against a staircase that is already stepping by up to full scale, and recorded because it is the second mechanism in §4.3 and would stop being harmless if the hold were ever stored in units of Δ. | ≤ 220 samples of stale step | **§4.3** |
| 9 | **BITS reaches 16 at exactly one knob position.** `2 + (p * 14) / 127` gives N = 16 only at p = 127; p = 126 is 15 bits. N = 2 gets ten positions, the rest nine. The transparent setting is one click wide. | 15 values over 128 positions | **§4.9** |
| 10 | **The rate table is generated for 44100 Hz and the engine has no sample-rate constant to check it against.** `gen_crush_table.py` hard-codes `SR = 44100`, and `fm1_crush_hz` ships absolute hertz derived from it. At any other engine rate every printed frequency is wrong by the ratio and the 200 Hz floor moves with it. | `SR = 44100` in one script, no engine-side assertion | **§4.2** |
| 11 | ~~**There is no parameter smoothing on either control**, and none is proposed.~~ **Closed, and it was backwards in both halves.** Both controls are FX slot globals, so each one's smoothing follows its KIND through `fm1_fx_slot_is_smoothed`. `FM1_FX_PKIND[FX_CRUSH]` is `K_PCT, K_SRATE, K_BITS`: **RATE is smoothed** — `K_SRATE` is not in `fm1_kind_is_smoothed`'s exempt list, so it slews like any continuous control — and **BITS is not**, because `K_BITS` *is* in that list. This row proposed the opposite of both: that RATE needs no smoothing and BITS might. BITS is exempt for the reason the list gives for every enum-like kind — there is nothing between 8 bits and 9 to interpolate, and sweeping through it would be sweeping through values the control cannot hold. | `K_BITS` exempt, `K_SRATE` not | **§4.3** |

Gaps 1 and 2 are the two to settle first, and in that order: gap 1 because
every other number here is unverified until there is a probe, and gap 2
because it determines what the probe is allowed to assume. Gap 3 is the one
that changes what a player hears, and it is a documentation and panel
question rather than a code one — the behaviour is correct and the label is
silent about it. Gaps 4, 5 and 7 are each a single line and should be fixed
with whichever change next touches that file.
