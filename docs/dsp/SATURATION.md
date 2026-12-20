# The two waveshapers: WAVEFOLDER and OVERDRIVE

Two blocks, one page, because they are the same operation — a memoryless
function applied to each sample — and because almost everything that is true
of one is the *opposite* of what is true of the other. A clipper flattens the
peaks and produces a short, ordered, odd-harmonic series. A folder sends the
peaks back down again and produces a long, disordered one that reaches past
Nyquist at any drive worth using. Writing them together is the only way to
state the difference with numbers rather than with adjectives.

They appear in three places and they do not agree with each other in any of
them:

```
dsp/engine/fm1_rack.h    fx_fold1 (FX_FOLD), fx_drive1 (FX_DRIVE)
dsp/engine/fm1_slot.h    fm1_slot_fold (SL_FOLD), SL_DRIVE
dsp/shared/fm1_fixed.h   fm1_saturate -- the shared cubic, also the mixer DRIVE
dsp/host/saw_probe.cc    the measurement harness section 5 extends
```

This document says what the two blocks **are**. The code is judged against
this, not the other way round. Where the code departs from it today, that is
recorded in section 7 and is **not** fixed here.

Every number below was computed from the formulas in section 1 and confirmed
against a time-domain simulation of the same additive saw `saw_probe.cc`
generates, at 44.1 kHz. Where a number is a measurement of the **shipped**
code it says so.

---

## 1. The reference algorithms

### 1.1 A folder is not a clipper, and the difference is the whole document

| | **CLIPPER** (FX_DRIVE) | **FOLDER** (FX_FOLD) |
| --- | --- | --- |
| Transfer shape | monotonic, saturating | **non-monotonic** — output comes back *down* as input rises |
| Derivative | goes to zero | changes **sign**, repeatedly |
| Harmonic series | short, ordered, falling | long, **non-monotonic**, with nulls |
| Highest significant harmonic | fixed by the polynomial degree | rises with drive, **without bound** |
| Output level vs drive | rises, then flattens | **falls**, non-monotonically |
| Fundamental vs drive | always rises | can reach **exactly zero** (§2.6) |
| Aliasing at 1x | −26 dBc at 2x drive | **−20 dBc** at the same drive |

The last two rows are the ones that cost money. A clipper can be gain-staged
by a single number because its fundamental is monotonic in drive; a folder
cannot, because its fundamental has zeros in it. A clipper built from a
degree-*N* polynomial has an **exact** input bandwidth below which it cannot
alias at all; a folder has no such bandwidth at any drive, because the number
of harmonics it makes is unbounded. §3 and §4 are those two facts worked out.

> **The one-line version for the panel:** DRIVE makes a signal *thicker*. FOLD
> makes it into a *different signal*. They are not two settings of one effect.

### 1.2 The overdrive: the odd cubic, and why a polynomial at all

The curve the whole instrument already shares (`fm1_saturate`):

```
    y = 1.5u - 0.5u^3          |u| <= 1
    y = sign(u)                |u| >  1
```

Normalised so that full scale in is full scale out: `y(1) = 1.5 - 0.5 = 1`.
Odd symmetric by construction, `y(-u) = -y(u)`, which is where §2.1's whole
harmonic argument comes from.

**This project keeps the cubic, and the reason is not tone — it is §3.** A
cubic is a polynomial of degree 3, so it multiplies bandwidth by **exactly
three** and never by more. An input band-limited to `fs/6` therefore produces
*no* component above `fs/2`, and the block aliases by **exactly zero**, not
by "an acceptable amount". Measured: a 436 Hz additive saw truncated at
`fs/6 = 7350 Hz` through the cubic reads **−264 dBc** of non-harmonic energy,
which is the double-precision floor of the measuring instrument and not a
property of the shaper.

No transcendental saturator can make that claim at any price. That is the
argument, and it is worth more than the small tonal differences between the
candidates:

| Candidate | Degree | Exact alias-free input band | Cost (emu instr) | Verdict |
| --- | --- | --- | --- | --- |
| **cubic `1.5u − 0.5u³`** | **3** | **fs/6 = 7350 Hz** | **~17** | **the choice** |
| quintic `(15u − 10u³ + 3u⁵)/8` | 5 | fs/10 = 4410 Hz | ~23 | band too narrow to be musical |
| `tanh(gu)/tanh(g)` | ∞ | **none** | ~11 (table + lerp) | cheaper and strictly worse here |
| hard clip | ∞ | none | ~4 | the reference for how bad it gets |

`tanh` is the textbook soft clipper and it is the wrong one for *this* chip.
It is not more expensive — a 128-entry Q15 table with a linear interpolation
is cheaper than two multiplies — but its Taylor series never terminates, so
there is no input bandwidth at which its aliasing is zero, only bandwidths at
which it is small. On a part with 816 spare cycles a frame, "zero for free"
beats "small for the same price".

The cubic's one weakness is the hard clip above `|u| = 1`, which *is* of
infinite order and does break the bandwidth guarantee. §3.3 measures the
damage and §3.5 says what to do about it.

### 1.3 The Chebyshev view: the harmonic expansion is the polynomial

Substitute `u = cos(θ)` and the Chebyshev identity `cos(nθ) = T_n(cos θ)`
turns the polynomial directly into its harmonic series. For the cubic:

```
    u   = T1(u)
    u^3 = ( 3*T1(u) + T3(u) ) / 4

    y = 1.5*T1 - 0.5*(3*T1 + T3)/4
      = 1.125*T1(u) - 0.125*T3(u)
```

So at a full-scale sine the output is **1.125 of the fundamental and 0.125 of
the third harmonic, and nothing else at all**. This is not an approximation
and not a simulation result; it is an identity, and it is the single most
useful testable number on this page.

Three consequences, each of which retires a class of argument:

- **A degree-3 polynomial makes harmonics 1 and 3 and no others.** There is
  no fifth harmonic below the clip point. The comment in `fm1_fixed.h` and
  the two that copy it (`fm1_rack.h` above `fx_drive1`, `fm1_slot.h` in
  `SL_DRIVE`) all claim "third and fifth harmonic"; the fifth is **−327 dB**
  — the numerical zero of a double-precision FFT. It appears only once the
  hard clip engages (§2.3). Recorded as gap 1.
- **Designing a drive curve is choosing Chebyshev coefficients.** If a future
  revision wants a specific harmonic recipe — say, equal third and fifth —
  it is written down as `y = c1*T1(u) + c3*T3(u) + c5*T5(u)` and expanded back
  into powers of `u`. No listening required to get the spectrum right.
- **Only odd `T_n` may appear**, for the reason in §2.1, and only `n <= N`.

### 1.4 Fixed-point form of the cubic

```
    a   = |x|                               Q15
    if a >= 32767: return sign(x) * 32767
    a2  = (a * a)  >> 15                    Q15
    a3  = (a2 * a) >> 15                    Q15
    y   = (3*a - a3) >> 1                   Q15
    return x < 0 ? -y : y
```

Two multiplies, two shifts, one branch. **The magnitude form is mandatory and
is not a style choice**: an arithmetic right shift rounds toward negative
infinity, so computing on a signed value makes the negative half come out one
LSB short of the positive half. That single LSB is a DC offset *and* a second
harmonic — exactly the two things an odd-symmetric curve is chosen to avoid.
`fm1_fixed.h` already gets this right and says so; it is restated here because
it is the kind of thing a later optimisation removes.

**Width.** `a2` in Q15 costs the bottom bits of small signals: at `a = 32`
(−60 dBFS), `a2 = 0` and the curve degenerates to exactly `1.5a`. That is
harmless — it is the correct small-signal limit (§4.1) — but it means the
cubic cannot be tested for "bend" below about −48 dBFS, and a test that tries
will read a straight line and be right.

### 1.5 The wavefolder: the triangle fold, in closed form

Reflection about `|x| = 1`, repeated. Repeated reflection **is** a triangle
wave in the input, so it is evaluated directly rather than iterated:

```
    T(x) has period 4 and amplitude 1:

        T(x) =  x          -1 <= x <= 1
        T(x) =  2 - x       1 <= x <= 3
        T(x) =  T(x + 4)    everywhere
```

In Q15, period 4 is `4 * 32768 = 131072 = 2^17`, so the reduction is a mask
and there is no division — which is why `fx_fold1` is shaped the way it is.
A bounded reflection *loop* in its place is a silent wrong answer above its
bound and an ISR hang without one; this has neither failure mode and is
cheaper. That decision is correct and stays.

Its Fourier series in `x` is the standard triangle,

```
    T(x) = (8/pi^2) * SUM_{k odd} (-1)^((k-1)/2) * sin(k*pi*x/2) / k^2
```

and composing it with a sine input `x = a*sin(θ)` through Jacobi–Anger
(`sin(z sinθ) = 2 * SUM_{m odd} J_m(z) sin(mθ)`) gives the **exact** output
spectrum, which is what §5 tests against:

```
    H_m(a) = (16/pi^2) * SUM_{k odd} (-1)^((k-1)/2) * J_m(k*pi*a/2) / k^2
                                                        for m odd; H_even = 0
```

The `1/k^2` is the triangle's corners, and the corners are the problem: the
sum runs over *every* odd `k`, so there is always a `J_m` with a large
argument contributing to a high `m`. **A triangle fold has no spectral
rolloff that any drive setting can buy you.**

### 1.6 The sine fold, and why it is the better folder here

The Buchla-lineage alternative replaces the corner with a smooth turn:

```
    y = sin( (pi/2) * x )
```

Identical to the triangle for `|x| <= 1` to within 11 %, and identical in
intent: it turns over at `|x| = 1`, comes back down, and keeps going. Its
expansion is Jacobi–Anger with **one** term instead of a sum over `k`:

```
    z = pi*a/2          H_m(a) = 2 * J_m(z)      m odd, H_even = 0
```

A single Bessel function, which is the cleanest closed form any block in this
directory has. And `J_m(z)` falls away **super-exponentially** once `m > z`,
where the triangle's `1/k²` sum does not. The difference is not subtle:

| drive `a` | last harmonic above −40 dB, **triangle** | last harmonic above −40 dB, **sine** |
| --- | ---: | ---: |
| 1.5 | **15** | **5** |
| 2.0 | **27** | **7** |
| 2.44 | **27** | **7** |
| 3.0 | **25** | **7** |
| 4.0 | **39** | **9** |

Three to four times the bandwidth, for the same audible fold depth. §3.3
turns that into alias figures and §3.4 into cycles; the summary is that the
**sine fold at 2x oversampling beats the triangle fold at 4x** (−55.6 dBc
against −49.6 dBc) at a third of the cost.

**It is nearly free to implement.** `fm1_rack.h` already includes
`fm1_sine_table.h` (1024+1 entries, Q15) and already contains the
index-mask-two-loads-lerp pattern at `fm1_rack.h:2101`. The fold becomes:

```
    p   = (x * drive_q12) >> 12            Q15, may exceed +-1.0
    ti  = (p >> 5) & 1023                  1024 entries over 2 full-scale units
    fr  = p & 31
    a   = fm1_sine_table[ti]; b = fm1_sine_table[ti + 1]
    y   = a + (((b - a) * fr) >> 5)
```

No division, no 64-bit anything, and the wrap that makes it a *fold* is the
same `& 1023` that makes the table a table. ~13 instructions, against the
triangle's ~13. **The two folders cost the same and one of them has a quarter
of the bandwidth.**

Both are specified here because the triangle is what ships and a document
that only described the replacement would not be able to say what the gap is.

### 1.7 What "fold count" means, and what the knob must print

The transfer reverses direction at `|x| = 1, 3, 5, ...`. A signal whose peak
after the drive gain is `a` therefore crosses

```
    N(a) = floor( (a + 1) / 2 )        folds per quarter cycle
```

of them. `N` is the same for the sine fold, with `a = 2z/pi`.

**`N` is what the knob means, and it is what the panel should print**, not a
percentage. The reasons are concrete:

- `N` is what the listener hears. Each additional fold adds a visible kink to
  the waveform and a new cluster of harmonics; the sound changes at integer
  `N` and barely at all in between.
- `N` is what the alias budget is written against (§3.3). A FOLDS control
  calibrated in folds can be *clamped* at the fold count the oversampling
  affords. A control calibrated 0–127 cannot, because nobody can see where
  the budget ran out.
- `a <= 1` means `N = 0`: **the folder is a wire**. That has to be visible on
  the panel, because it is also true of the shipped code at the bottom of its
  knob (gap 5) and nothing says so.

**Requirement F1.** The FOLD drive maps so that the knob's bottom is `a = 1.0`
(`N = 0`, exactly transparent) and its top is the largest `a` the chosen
anti-aliasing affords, which §3.5 fixes at **`a = 2.0`, `N = 1`** for the 2x
path. The mapping is **linear in `a`**, not in decibels: fold count is linear
in amplitude and an exponential drive law would put six of the knob's eight
octaves inside `N = 0`.

### 1.8 Where the two blocks sit, and the ±8.0 bus

The FX bus is `FM1_FX_CEIL = 8 * 32768` — eight times full scale, on purpose,
because four voices at full level reach 4.0 and the headroom is the reason the
bus is `int32` at all (`fm1_rack.h:78`).

**Requirement S1.** Both shapers' *shaping* threshold is **Q15 full scale**,
and both must **clamp to the bus, not to Q15, on the way out**. A shaper whose
output saturates at `Q15_ONE` on a bus that carries 8.0 is an 18 dB hard clip
sitting in the middle of a channel the panel calls OVERDRIVE.

This is verbatim the lesson `fm1_rack.h` already records twice — once for the
comb at the top of the file, once for `fx_lphp1`, where exactly this fault was
found and removed and the measurements are written into the comment. Both
waveshapers still have it (gap 4). The correct arrangement:

```
    normalise:   u = x * drive, interpreted against Q15 full scale
    shape:       the cubic, or the fold, on u
    scale out:   y is in Q15 units; multiply by the makeup (S4) and
                 fx_clamp to FM1_FX_CEIL, never to Q15_ONE
```

A clipper's output genuinely cannot exceed `1.125` of full scale after the
makeup, so the bus-width clamp is almost never reached — which is the point.
It is there so that a hot input does not *also* get 18 dB of unrequested
limiting on its way through.

### 1.9 Fixed-point requirements, both blocks

| Quantity | Format | Why this and not less |
| --- | --- | --- |
| drive gain `g` | **Q12** | range 1.0 … 4.0; 12 bits give 0.00024 steps on a control whose smallest audible step is about 0.01 |
| `u = x*g` | **Q15 in int32** | peaks at 4.0 × 8.0 bus = 32× full scale = 2^20; int32 has room, int16 does not |
| cubic intermediates | **Q15** | §1.4; `a2` underflows below −48 dBFS and that is the correct limit |
| fold phase | **Q15, masked to 2^17** (triangle) or **2^16** (sine table) | the mask *is* the periodicity; a modulo would be a division |
| makeup `m` | **Q12** | range 0.12 … 1.0 (§4); 12 bits give 0.02 dB resolution at the top and 0.07 dB at the bottom |
| bias | **Q15, ±0.5 full scale** | §2.4 — ±0.125 is not enough to reach the even-harmonic region the control exists for |
| the shaped output | **int32, clamped to `FM1_FX_CEIL`** | §1.8 |

**No 64-bit anything is needed in either block.** The widest product is
`x * g` at 2^20 × 2^12 = 2^32 — which *does* overflow a signed 32-bit, and is
the one place care is required: clamp `x` to the bus ceiling (2^18) **before**
the multiply, giving 2^18 × 2^12 = 2^30, with a bit to spare. `fx_fold1`
currently reaches for `int64` here (gap 8) and does not need to.

---

## 2. Expected behaviour: harmonic expansion as testable numbers

Every claim in this section is a number, and §5 says how to measure it.

### 2.1 Why symmetry gives odd harmonics only, no even, and no DC

A memoryless shaper `f` applied to a sine produces a periodic output, so it
has a Fourier series. The symmetry of `f` decides which terms can be nonzero,
and the argument is three lines:

If `f` is **odd** (`f(-u) = -f(u)`) and the input is a sine (which is odd
about its zero crossings and half-wave antisymmetric — `s(t + T/2) = -s(t)`),
then the output inherits half-wave antisymmetry:

```
    y(t + T/2) = f( s(t + T/2) ) = f( -s(t) ) = -f( s(t) ) = -y(t)
```

A Fourier component `cos(2*pi*n*t/T)` satisfies that identity **only for odd
`n`**: shifting by half a period multiplies it by `(-1)^n`. So every even
harmonic has a coefficient of exactly zero, and `n = 0` — the DC term — is
even, so it is zero too.

**Claim H1.** With `BIAS` at its centre, both shapers produce **no even
harmonic and no DC**, at every drive, for any input that is itself half-wave
antisymmetric. Tolerance: every even harmonic **below −80 dBc**, and the DC
bin **below −80 dBFS**.

−80 dBc and not "zero" because the arithmetic is not exact: a single LSB of
rounding asymmetry in the magnitude/sign handling (§1.4) puts a second
harmonic and a DC offset in at roughly the quantisation floor. −80 dBc is
about 4 LSB on a Q15 full-scale signal and is a floor, not a tolerance band.

H1 is cheap to test and catastrophic to get wrong, so it is stated in the
absolute form `docs/dsp/README.md` reserves for that class of property: **DC
at the output of a waveshaper, with the bias centred, is a bug and never a
taste question.** It goes straight into a DAW.

### 2.2 The cubic's exact spectrum below the clip point

From §1.3, for a sine of amplitude `a <= 1`:

```
    H1 = 1.5*a - 0.375*a^3
    H3 = 0.125*a^3
    H5 = H7 = ... = 0            exactly

    H3/H1 = a^2 / (12 - 3*a^2)        <- the testable ratio
```

**Claim H2.** At the stated input amplitudes, with the drive at unity and the
bias centred, the third harmonic shall sit at these levels relative to the
fundamental, within **±0.3 dB**, and no other harmonic shall exceed
**−70 dBc**:

| input amplitude `a` | dBFS | `H1` | `H3/H1` | **dB** | THD |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0.125 | −18.1 | 0.1868 | 0.00131 | **−57.67** | 0.13 % |
| 0.25 | −12.0 | 0.3691 | 0.00529 | **−45.53** | 0.53 % |
| 0.5 | −6.0 | 0.7031 | 0.02222 | **−33.06** | 2.22 % |
| 0.7071 | −3.0 | 0.9281 | 0.04762 | **−26.44** | 4.76 % |
| **1.0** | **0.0** | **1.1250** | **0.11111** | **−19.08** | **11.11 %** |

`H3/H1 = 1/9` at full scale is the identity from §1.3 and is the anchor of the
whole table. A measurement that disagrees with it is measuring something other
than this curve.

**Claim H3 (the small-signal gain).** As `a → 0` the cubic's gain tends to
exactly **1.5, which is +3.522 dB**. Measured at `a = 0.125`: **+3.49 dB**.

H3 is listed as a *claim* and not as a note because it is the root of the
gain-staging fault in §4: `fm1_saturate` is **not** unity at low level, and a
DRIVE knob whose bottom position calls it with `g = 1.0` is a +3.5 dB boost
wearing the word "off".

### 2.3 Above the clip point: where the fifth harmonic actually comes from

Once `|g*a| > 1` the hard clip engages and the shaper stops being degree 3.
Measured (FFT of the shaped sine, 4096 points):

| drive `g` at full scale | `H1` | **H3** | **H5** | **H7** | **H9** | **H11** |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.0 | 1.1250 | −19.08 | — | — | — | — |
| 1.414 | 1.2055 | −13.60 | −28.56 | −45.45 | −47.65 | −56.73 |
| 2.0 | 1.2405 | −11.41 | −20.00 | −30.88 | — | −43.75 |
| 4.0 | 1.2652 | −9.98 | −15.33 | −19.66 | −23.85 | −28.34 |
| 8.0 | 1.2712 | −9.65 | −14.31 | −17.56 | −20.19 | −22.51 |
| **square wave limit** | 4/π | **−9.54** | **−13.98** | **−16.90** | **−19.08** | **−20.83** |

(dB relative to the fundamental. Dashes are harmonics below −180 dBc, which
happen where a `J`-like cancellation puts a true zero.)

**Claim H4.** At `g = 8` the series shall be within **1.5 dB** of the square
wave's `1/n` at every odd `n <= 11`. This is the sanity check that the clip is
a clip: there is no other function it can be converging to.

The row that matters musically is `g = 2`: `−11.4 / −20.0 / −30.9` is a
recognisable "warm" series, falling about 10 dB per odd harmonic. By `g = 8`
it is falling 4 dB per harmonic and is a fuzz. **The useful range of this
curve is `g = 1` to about `g = 4`**, which is what `FX_DRIVE` already chose
and chose correctly.

### 2.4 Asymmetry: what BIAS adds, and the DC that comes with it

Adding a constant `b` to the input before an odd shaper destroys the half-wave
antisymmetry of §2.1, and all three suppressed quantities come back at once:

```
    f(b + a sinθ)  =  f(b) + f'(b)*a*sinθ + (1/2)*f''(b)*a^2*sin^2θ + ...
                      ^^^^                  ^^^^^^^^^^^^^^^^^^^^^^
                      DC                    even harmonics (sin^2 = (1-cos2θ)/2)
```

The second-order term is the whole story: `sin²θ = (1 − cos 2θ)/2` contributes
**a second harmonic and a DC offset of equal magnitude**. They are not two
effects; they are one effect seen twice, which is why the knob that gives a
player the even harmonics they want also gives them a thump they do not.

For the cubic, `f''(u) = -3u`, so near `u = 0` the second-harmonic amplitude
grows **linearly with the bias** and the two are locked together exactly.

**Claim H5.** With `BIAS` off centre by `b`, the second harmonic and the DC
offset shall both be present, and shall track each other: `|DC| / |H2|` within
**±2 dB of 1.0** for `|b| <= 0.25` full scale.

**Claim H6 (the requirement this forces).** A waveshaper with an asymmetry
control shall be followed by a **DC blocker** on its output, a one-pole
highpass at **5 Hz**, before the wet/dry mix. The blocker removes the DC and
leaves the second harmonic, because the second harmonic is what the control is
*for* and the DC is the side effect.

Residual DC after the blocker: **below −70 dBFS** at every bias position with
no input. With a full-scale 55 Hz saw input, the fundamental shall be
attenuated by **less than 0.1 dB** by the blocker's own rolloff — a 5 Hz
corner is 0.004 dB down at 55 Hz, so this is free.

**There is no DC blocker on either shaper today** (the only one in the rack is
inside the reverb) and the bias controls run without one. Gap 3.

### 2.5 The folder's spectrum

From §1.5 and §1.6. Sine input of amplitude `a` (after drive), bias centred.
Measured by FFT, and matching the Bessel closed form to within 0.0004:

**Sine fold, `H_m = 2*J_m(pi*a/2)`:**

| `a` | `N` | `H1` | `H3` | `H5` | `H7` | `H9` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.0 | 0 | **+1.1336** | 0.1381 | 0.0045 | 0.0001 | ~0 |
| 2.0 | 1 | **+0.5692** | 0.6669 | 0.1043 | 0.0068 | 0.0003 |
| 2.4393 | 1 | **+0.0001** | 0.841 | 0.227 | 0.024 | 0.001 |
| 3.0 | 1 | **−0.5633** | 0.8117 | 0.4460 | 0.0776 | 0.0070 |
| 4.0 | 2 | −0.4248 | 0.058 | 0.746 | 0.315 | 0.058 |

**Triangle fold**, same inputs — note how much later it falls away:

| `a` | `H1` | `H3` | `H5` | `H7` | `H9` | `H11` | last > −40 dB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.0 | 1.0000 | 0 | 0 | 0 | 0 | 0 | **n = 1** (a wire) |
| 1.5 | 0.8427 | 0.351 | 0.039 | 0.058 | 0.007 | 0.024 | **n = 15** |
| 2.0 | 0.4360 | 0.551 | 0.110 | 0.039 | 0.055 | 0.020 | **n = 27** |
| 3.0 | 0.5015 | 0.711 | 0.300 | 0.109 | 0.011 | 0.032 | **n = 25** |
| 4.0 | 0.3260 | 0.034 | 0.606 | 0.272 | 0.016 | 0.020 | **n = 39** |

**Claim H7.** The folder's measured harmonics shall match the Bessel closed
form of §1.5 / §1.6 within **±0.5 dB** for every `H_m` above −40 dBc, at every
drive. This is the strongest claim on the page: the folder's spectrum is an
*exact* function with no free parameters, so any disagreement is a fault in
the shaper, the drive mapping, or the fixed-point width — and the three can be
told apart by *which* harmonics disagree.

**Claim H8.** `H3 > H1` for `a >= 2.0`. The third harmonic overtaking the
fundamental is the defining audible event of folding, and a FOLD knob that
never reaches it is not a wavefolder (§7, gap 5).

### 2.6 The fundamental null — the folder's signature, and a trap

`J1(z)` has its first zero at `z = 3.8317`, which is `a = 2z/π = 2.4393`.
**At that drive the fundamental vanishes completely.** Measured on the sine
fold: `H1` falls to **−93.7 dBc** while the output RMS is only 8.9 dB down.
The triangle folder has the same null, shallower: `H1 = 0.033`, −37 dBc.

This is correct behaviour, it is one of the reasons anyone owns a wavefolder,
and it is also:

- the reason **a folder cannot be gain-compensated on its fundamental** (§4.3)
  — the compensation would be a division by zero;
- the reason a test written as "the fundamental must track the drive" will
  fail a correct folder;
- a thing a player will report as a fault (§6.4).

**Claim H9.** The fundamental null shall occur at `a = 2.44 ± 0.05` and shall
be at least **25 dB deep** on the triangle fold, **60 dB** on the sine fold.
Its *position* is the calibration check for the whole drive mapping: it is the
only point on the folder's knob whose exact location is known from theory.

---

## 3. Aliasing

This is the central problem of a waveshaper and the reason the saw method is
worth more here than anywhere else in this directory. A filter cannot create a
frequency; a waveshaper creates nothing but.

### 3.1 Why a saw, and the one rule that makes the measurement possible

An ideal saw has harmonic `n` at exactly `1/n`, and **every intermodulation
product of a harmonic series is itself a harmonic of the same fundamental** —
sums and differences of multiples of `f0` are multiples of `f0`. So in the
output of a waveshaper fed a saw:

- every component **at** a multiple of `f0` is either a harmonic the shaper
  was supposed to make, or a shaped product that legitimately landed there;
- every component **not** at a multiple of `f0` can only have got there by
  folding around Nyquist. **It is aliasing, by construction, with nothing else
  it could be.**

That is a complete separation of the two quantities, from one pass, with no
reference recording — which no sine sweep can give.

**The rule that makes it work — and the trap that silently destroys it.**
An output component at `n*f0` with `n*f0 > fs/2` aliases to `|fs - n*f0|`. If
`fs/f0` is an **integer**, that is `f0*(fs/f0 - n)` — still an exact multiple
of `f0`. **Every alias lands on a harmonic bin and the measurement reads
zero aliasing from a shaper that is tearing the band apart.**

In the probe's terms (`saw_probe.cc`: `periods` whole cycles in a `win`-sample
window, harmonic `n` at DFT bin `n*periods`):

> **Requirement M1.** `gcd(periods, win)` **must equal 1**. The probe shall
> assert this and refuse to run otherwise.

With `gcd = 1`, bin `k` is a harmonic bin if and only if `k mod periods == 0`,
and **every other bin in the spectrum is alias plus quantisation noise**. The
existing probe's choices already satisfy it by luck — 440 Hz gives
`periods = 654`, `win = 65551`, `gcd = 1` — and the counter-example is one
knob click away: `f0 = 344.53 Hz` gives `periods = 512`, `win = 65536`,
`gcd = 512`, and the alias measurement becomes identically zero for every
shaper at every drive.

**The two numbers reported.**

```
    A_tot   = 10*log10( SUM over non-harmonic bins of |X[k]|^2 / |X[periods]|^2 )
    A_worst = 20*log10( max over non-harmonic bins of |X[k]| / |X[periods]| )
```

Both in **dBc** — decibels relative to the output fundamental, not to full
scale, because that is the ratio a listener hears and it is independent of
where the gain staging sits.

### 3.2 What is acceptable

Aliased energy is uniquely unpleasant because it is **inharmonic and it moves
the wrong way**: raise the note by a fifth and the aliases come *down* a
fifth. The ear has no model for it, so it reads as detuning, as grit, or as
ring modulation rather than as distortion, and it gets worse exactly where the
instrument is most exposed — high notes played quietly.

| Level | Reads as | Verdict |
| --- | --- | --- |
| above −20 dBc | obviously broken; a second, detuned instrument | **unshippable** |
| −20 to −35 dBc | "gritty", "cheap", "it detunes up high" | **the hard floor: never cross** |
| −35 to −50 dBc | audible on a clean high note, masked in a mix | acceptable only at the extreme of a control |
| −50 to −65 dBc | inaudible except A/B on headphones | **the target** |
| below −65 dBc | below the 16-bit floor of the material | not worth paying for |

**Claim AL1 (the target).** At `f0 ∈ {55, 110, 440 Hz}`, at **every** position
of DRIVE / FOLD and BIAS: `A_tot <= −50 dBc` and `A_worst <= −60 dBc`.

**Claim AL2 (the floor, which is a hard fail).** At the same fundamentals and
every control position: `A_tot <= −35 dBc` and `A_worst <= −45 dBc`. AL2 is
not a relaxation of AL1 — it is the line below which the block does not ship
at all, and it is the line both blocks are on the wrong side of today (§7).

**Claim AL3 (high notes).** At `f0 = 1760 Hz` (A6), where the input saw has
only 11 harmonics and every one of them is multiplied into the fold-back
region: `A_tot <= −40 dBc`, `A_worst <= −50 dBc`.

AL3 is separated out because the alias floor is **worse at high notes, not
better**, and the instinct is the opposite. A 110 Hz saw spreads its shaped
energy over 175 harmonics, and what folds back is the thin top of that
spread. A 1760 Hz saw puts all of its energy into 11 partials, each of which
lands somewhere loud. Measured on the shipped triangle folder at `a = 2`:
**−25.5 dBc at 110 Hz, −19.6 dBc at 436 Hz, −12.5 dBc at 1750 Hz.**

**Claim AL4 (the quantisation floor is not aliasing).** A pass-through must
read `A_tot <= −250 dBc` on the host in double, and the probe shall report the
figure for an unshaped saw at the same amplitude alongside every result.
Anything within 3 dB of that figure is the instrument, not the block.

### 3.3 The mitigations, measured

All figures are `A_tot` / `A_worst` in dBc, on a 436 Hz additive saw with 45
harmonics (up to 19.6 kHz), 44.1 kHz, `win = 8192`, `periods = 81`,
`gcd = 1`. Oversampling is **ideal** (spectral zero-pad and brickwall
decimate) and is therefore a **floor**, not a promise: a real polyphase
half-band adds its own stopband leakage on top.

**OVERDRIVE (cubic), drive `g = 2.0`:**

| Treatment | `A_tot` | `A_worst` | Comment |
| --- | ---: | ---: | --- |
| none (what ships) | **−26.0** | −39.6 | fails AL2 |
| ADAA, first order | **−34.4** | −45.8 | +8 dB for a division per sample |
| 2x oversampling | **−46.1** | −58.4 | +20 dB |
| 4x oversampling | **−70.5** | −88.2 | +44 dB |
| **input band-limited to fs/6** | **−38.3** | −47.1 | +12 dB for one filter |
| **fs/6 + 2x** | **−65.6** | **−79.6** | **+40 dB. The recommendation.** |

And at `g = 1.0`, where the hard clip never engages and the degree-3
bandwidth argument of §1.2 holds exactly:

| Treatment | `A_tot` | `A_worst` |
| --- | ---: | ---: |
| none | −30.8 | −43.1 |
| **input band-limited to fs/6** | **−263.7** | **−279.8** |

**That is not a typo and it is not rounding.** Below the clip point, the
cubic on a `fs/6`-limited input does not alias *at all*; the figure is the
double-precision floor of the measuring instrument. One filter, zero aliasing,
exactly, provably, at a cost of 48 device cycles a frame. This is the single
best value anywhere in this document and it exists only because the shaper is
a polynomial of finite degree (§1.2).

**WAVEFOLDER, `a = 2.0` (N = 1):**

| Treatment | triangle `A_tot` | sine `A_tot` |
| --- | ---: | ---: |
| none (what ships) | **−19.6** | −19.5 |
| input band-limited to fs/6 | −33.4 | — |
| ADAA, first order | −29.7 | — |
| 2x oversampling | −38.7 | **−55.6** |
| ADAA + 2x | −44.7 | — |
| fs/6 + 2x | −47.4 | — |
| 4x oversampling | −49.6 | **−173.2** |

Three things fall out of that table and all three are decisions:

1. **At 1x the two folders are identical** (−19.6 against −19.5). The sine
   fold buys nothing on its own; its narrower spectrum only pays once there is
   a filter to keep the fold-back out of, i.e. only with oversampling.
2. **Sine + 2x (−55.6) beats triangle + 4x (−49.6)** at roughly a third of the
   cost. That is the recommendation.
3. **Band-limiting helps the folder too** — 14 dB for one filter — but it can
   never make it exact, because a fold is of infinite order at every drive.
   There is no `fs/K` for a folder. §1.2's guarantee is a property of
   polynomials and the folder does not have it.

**And the limit nobody can buy their way out of — alias floor against fold
depth, sine fold, 2x oversampling:**

| `a` | `N` | `A_tot` at 2x | verdict against AL1 / AL2 |
| --- | ---: | ---: | --- |
| 1.5 | 0 | **−68.0** | passes AL1 with 18 dB spare |
| 2.0 | 1 | **−55.6** | **passes AL1** |
| 3.0 | 1 | −35.1 | fails AL1, scrapes AL2 |
| 4.0 | 2 | **−14.6** | **fails AL2 by 20 dB** |

**Requirement AL5.** The top of the FOLD control is set by this table and not
by taste. At 2x, the ceiling is **`a = 2.0`**. A second fold (`N = 2`) is not
affordable at 2x at any note, and `a = 4` at 2x is −14.6 dBc, which is
audibly a different, detuned instrument. If `N = 2` is wanted later it costs
4x oversampling and gets its own cost justification.

### 3.4 Cost, and what fits

Counted as pi32v2 instructions and **doubled for the device**, the convention
`docs/dsp/CHORUS.md` §3 and `GRANULAR.md` use (`docs/MEASUREMENTS.md` measures device against
emulator at 1.90x on the heavy config). One "frame" is one **stereo** frame,
both sides, because the rack is stereo.

Budget: **5,442 cycles a frame** (1,393,152 per 256-frame block). The device
sits at 85 % with 3 voices and 4 FX, so the spare is **≈816 device cycles a
frame, for everything**.

**Unit costs**, from the shape of the existing code: a one-multiply first-order
allpass section (`y = a*(x − y1) + x1`) ≈ **7**; an `fm1_tpt_t` SVF tick ≈
**12** (FILTER.md §1.4: five lines, three multiplies); a table lookup with a
linear interpolation ≈ **10** (`fm1_rack.h:2101`); a 32/32 reciprocal by
normalise + 256-entry table + one Newton step ≈ **18**.

| Option | emu / frame | **device / frame** | % of 5,442 | **% of the 816 spare** |
| --- | ---: | ---: | ---: | ---: |
| `fx_fold1` as it stands, stereo | 26 | **52** | 1.0 % | **6 %** |
| `fx_drive1` as it stands, stereo | 34 | **68** | 1.2 % | **8 %** |
| sine fold instead of triangle | 26 | **52** | 1.0 % | **6 %** (a swap, not an addition) |
| **+ input band-limit, one SVF per side** | +24 | **+48** | 0.9 % | **6 %** |
| **+ makeup gain (block-rate solve, 1 mul/sample)** | +4 | **+8** | 0.1 % | **1 %** |
| **+ DC blocker, one-pole per side** | +12 | **+24** | 0.4 % | **3 %** |
| + ADAA, first order (reciprocal + quartic + branch) | +60 | **+120** | 2.2 % | **15 %** |
| **+ 2x oversampling** (4-section polyphase IIR half-band each way, shaper twice) | +130 | **+260** | 4.8 % | **32 %** |
| + 4x oversampling (two cascaded stages, shaper 4x) | +440 | **+880** | 16.2 % | **108 %** |

**What fits.**

- **The cheap set — band-limit + makeup + DC blocker — is 80 device cycles a
  frame, 10 % of the spare, and it fixes gaps 2, 3, 4 and 6 at once.** On the
  overdrive below the clip point it also delivers exact zero aliasing. It
  should be built first and it is not close.
- **2x oversampling fits, once.** 260 cycles is 32 % of everything left, for
  one channel. Two folders at 2x is 64 % of the spare and the answer is no.
  **Requirement AL6: oversampling is per-channel and gated on the control
  position** — at `a <= 1.0` (FOLD) or `g*peak <= 1.0` (DRIVE) the shaper
  cannot alias at all and the oversampler must be *skipped*, not run with a
  neutral coefficient. That is the same compare-and-skip rule REVERB.md §6.1
  imposes on the output EQ, and for the same reason.
- **ADAA does not fit, and would not be worth it if it did.** 120 cycles for
  8–10 dB, against 260 for 20–40 dB; half the cycles for a fifth of the
  result. It also needs a per-sample reciprocal, and the ill-conditioned
  branch at `|x[n] − x[n−1]| < eps` is a *signal-dependent* branch in the
  inner loop, which is the one thing a fixed-cycle-budget audio ISR must not
  have. **Rejected**, and recorded here so it is not re-proposed.
- **4x oversampling does not fit.** 880 device cycles a frame is more than the
  entire remaining headroom of the instrument, for one effect channel.

**The half-band filter requirement**, since "2x oversampling" is not a
specification on its own:

> **Requirement AL7.** The 2x interpolator and decimator shall be a polyphase
> IIR half-band with **two first-order allpass sections per branch** (four per
> direction), stopband **≥ 70 dB** above `0.55*fs`, passband ripple
> **≤ 0.1 dB** below `0.45*fs`. 70 dB is chosen so the filter's own leakage
> sits about 10 dB below the −60 dBc `A_worst` target of AL1 and therefore
> does not set the result. The transition band means content between
> `0.45*fs` and `0.5*fs` is not preserved through the oversampler; that is
> accepted, and it is why the band-limit of §3.3 is specified *as well as*
> the oversampling and not instead of it.

### 3.5 The decision

| | **OVERDRIVE** | **WAVEFOLDER** |
| --- | --- | --- |
| Curve | the odd cubic, kept | **replace the triangle with the sine fold** |
| Always on | input band-limit at `fs/6`, makeup, DC blocker | input band-limit at `fs/6`, makeup, DC blocker |
| Drive range | `g = 1 … 4` | **`a = 1 … 2`, N = 0 … 1** |
| 2x oversampling | gated: on only once `g*peak > 1` | gated: on only once `a > 1` |
| Expected `A_tot` | **−264 dBc** below clip, **−65.6** at `g = 2` | **−55.6 dBc** at `a = 2` |
| Cost, device cycles/frame | 68 + 80 + (260 when gated on) | 52 + 80 + (260 when gated on) |

---

## 4. Gain staging: a drive control is not a volume control

### 4.1 The requirement

**Claim G1.** Sweeping DRIVE or FOLD from 0 to 127 with a fixed input shall
change the **output RMS by no more than ±1.5 dB** across the whole range, and
by no more than **0.5 dB between adjacent positions**. The *timbre* changes;
the *level* does not.

**Claim G2.** At the **bottom** of the DRIVE or FOLD control the block shall
be **unity**, within ±0.1 dB, at every input level. The bottom of the knob is
"no effect", and a player who cannot get back to no effect cannot A/B the
knob at all.

G2 needs stating separately from G1 because a block can satisfy G1 perfectly
while sitting 3.5 dB hot at every position — which is exactly what ships
(§7, gap 2).

### 4.2 Why it is violated by default, with numbers

The cubic's small-signal gain is exactly **1.5 (+3.52 dB)** (§2.2, claim H3)
and its large-signal gain is 1.0 by construction. **So the curve is a
compressor with 3.5 dB of makeup already baked in**, and a drive knob that
simply scales the input before it inherits all of that plus the drive itself.

Measured, a −6 dBFS sine (`a = 0.5`) through `fm1_saturate` at the shipped
`FX_DRIVE` gain law `g = 1 + 3*p1/127`:

| knob `p1` | `g` | output `H1` | **vs input** | output RMS | **makeup needed** |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 1.000 | 0.7031 | **+2.96 dB** | +2.96 dB | **−2.96 dB** |
| 16 | 1.378 | 0.9108 | +5.21 dB | +5.22 dB | −5.21 dB |
| 32 | 1.756 | 1.0632 | +6.55 dB | +6.58 dB | −6.55 dB |
| 64 | 2.512 | 1.1857 | +7.50 dB | +7.64 dB | −7.50 dB |
| 96 | 3.268 | 1.2234 | +7.77 dB | +8.03 dB | −7.77 dB |
| 127 | 4.000 | 1.2405 | **+7.89 dB** | +8.24 dB | **−7.89 dB** |

**+2.96 dB at the bottom of the knob** (G2 violated) and **4.9 dB of rise
across it** (G1 violated by more than 3x). The player turns DRIVE up, it gets
louder, and louder is the single most reliable way to make something sound
better — so the control lies about its own effect. That is the fault
`docs/dsp/README.md` opens with, in a different block.

**And it is level-dependent, which is why one number cannot fix it.** The same
sweep with a **full-scale** input gives `H1` of 1.1250 → 1.2405, a rise of
only **1.0 dB**, because the curve is already saturating. A static makeup
table calibrated at full scale leaves 7 dB of error at −12 dBFS, and one
calibrated at −12 dBFS crushes the loud material by the same amount.

### 4.3 The compensation, and why the two blocks need different ones

**OVERDRIVE — compensate on the fundamental, from the block's input peak.**

The fundamental gain has a closed form below the clip (§2.2), so the makeup
does too:

```
    once per block:
        p = peak |x| over the previous block, Q15, clamped to Q15_ONE
        v = min( (p * g) >> 12, Q15_ONE )            the drive'd peak
        H1_norm = 1.5 - 0.375 * v^2                   Q12, two multiplies
        m = reciprocal(H1_norm)                       Q12, one 18-instruction recip
    per sample:
        y = (shape(x * g) * m) >> 12                  one multiply
```

Four multiplies and one reciprocal **per block**, one multiply per sample:
8 device cycles a frame. Above the clip (`v` pinned at 1.0) `H1_norm` is wrong
— the true `H1` keeps creeping from 1.125 to 1.27 — so a **32-entry Q12 table
indexed by `log2(g*p)`** covers `v > 1`, generated offline from §2.3's
measured column. Interpolated linearly; the function is smooth and monotonic
so 32 entries are ample.

Using the **block's input peak** rather than a fixed reference is what makes
G1 hold at every level instead of at one. It is one extra `max` in a loop that
already touches every sample.

> **Why the fundamental and not the peak or the RMS.** Peak-normalising a
> clipper makes it *louder*: clipping lowers the crest factor, so at equal
> peak the RMS rises and so does the loudness. RMS-normalising removes some of
> the thickening the effect exists to produce, because the added harmonics are
> part of the RMS. Normalising the **fundamental** leaves the fundamental
> where the player put it and lets the harmonics stack on top, which is what
> "adding drive" means. The residual loudness rise from the harmonics
> themselves — 0.2 dB at `g = 2`, 0.6 dB at `g = 4`, from the RMS column above
> — is the *character* and must not be compensated away.

**WAVEFOLDER — compensate on RMS, from a static table.**

The folder's fundamental goes to zero (§2.6), so dividing by it is not an
option at any price. Compensate RMS instead, from a table indexed by the knob,
because unlike the clipper the folder's output RMS is **almost independent of
input level** once the input is at or near full scale — the fold wraps
whatever it is given into the same ±1.0 range.

Measured output RMS against a full-scale sine input (reference 0.7071):

| `a` | triangle fold | **sine fold** |
| ---: | ---: | ---: |
| 1.0 | 0.00 dB | +1.15 dB |
| 1.5 | −0.76 dB | +1.00 dB |
| 2.0 | **−2.90 dB** | −1.08 dB |
| 2.44 | **−3.30 dB** | −1.21 dB |
| 3.0 | −0.65 dB | +0.73 dB |
| 4.0 | −2.56 dB | −0.76 dB |

The triangle fold needs **3.3 dB** of non-monotonic correction; the sine fold
needs **2.4 dB**, and only **2.2 dB** over the `a = 1 … 2` range §3.5 settles
on. **Over that range the sine fold is within ±1.2 dB of flat with no
compensation at all** — a third argument for it, after bandwidth and cost.

**Claim G3.** The makeup is a **128-entry Q12 table indexed by the knob**,
generated offline from the RMS column, and applied as one multiply per sample
(8 device cycles a frame). Because the correction is non-monotonic, it cannot
be a formula and must not be approximated by one.

**Claim G4.** The makeup table shall be generated by the same script that
generates the drive mapping, from the same closed forms, so the two cannot
disagree — the rule `scripts/gen_tpt_table.py` already establishes for the
filter.

---

## 5. The acceptance test

One additive sawtooth measures the harmonic expansion, the aliasing, the DC
and the gain staging **in a single pass**, because the four live in disjoint
sets of DFT bins. `dsp/host/saw_probe.cc` implements the excitation; this
section specifies a `shaper_probe` built on it. Everything below is written to
be implementable from this text alone.

### 5.1 The excitation

As `docs/dsp/README.md` requires, plus one addition that is specific to
non-linear blocks:

1. **Additive, not a ramp.** `sum sin(2*pi*n*f0*t)/n` for
   `n = 1 .. floor(0.45*fs/f0)`. Peak-normalise and record the scale, so
   harmonic `n` went in at exactly `scale/n`. A naive ramp already aliases,
   and its aliases would be indistinguishable from the shaper's.
2. **A whole number of periods in the window.** `periods = round(65536*f0/fs)`,
   `win = round(periods*fs/f0)`, `f0_exact = fs*periods/win`. Harmonic `n`
   lands dead centre in bin `n*periods`.
3. **`gcd(periods, win) == 1`, asserted and fatal** (requirement M1, §3.1).
   Without it the alias measurement is identically zero and the test passes a
   broken block. This is the one requirement here that does not exist for any
   other block in this directory.
4. **Settle.** Two full passes discarded. A memoryless shaper needs none, but
   the band-limit filter, the oversampler and the DC blocker all have state
   and all are inside the block under test.
5. **Self-check.** A pass-through must read 0.000 dB at every harmonic within
   0.001 dB **and** `A_tot <= −250 dBc`. Then the **unshaped saw at the test
   amplitude**, which gives the quantisation floor that AL4 compares against.

**Amplitudes.** Unlike the filter, a waveshaper's behaviour *is* a function of
level, so every test runs at three:

| Level | Peak (Q15) | dBFS | Used for |
| --- | ---: | ---: | --- |
| **FULL** | 31128 | −0.5 | §2.3's clip region, AL1–AL3, G1 |
| **NOMINAL** | 16384 | −6.0 | §2.2's harmonic table, G1, G2 |
| **QUIET** | 2048 | −24.1 | H3 small-signal gain, G2, the DC claims |

### 5.2 Separating the three quantities

From one output spectrum of length `win`:

```
    HARMONIC bins   k = n*periods,  n = 1 .. floor((win/2)/periods)
    DC bin          k = 0
    ALIAS bins      every other k in 1 .. win/2 - 1
```

- **Harmonic content** → §2's claims. Read `|X[n*periods]|` against the
  closed forms of §1.3 / §1.5 / §1.6.
- **Alias content** → §3's claims. `A_tot` and `A_worst` over the alias bins.
- **DC** → §2.4's claims. `|X[0]|` in dBFS.
- **Even harmonics** → `n` even in the harmonic set; H1's −80 dBc bound.

### 5.3 Pass/fail

Every test sweeps the full control (0…127, step 1; step 4 for the fast run)
and **fails on any single position**. An average across the knob hides exactly
the faults this is looking for — a non-monotonic makeup table being the
obvious one.

| # | Claim | Procedure | Pass |
| --- | --- | --- | --- |
| **W1** | H1 symmetry | FULL, bias centred, every drive, both blocks | every **even** harmonic **≤ −80 dBc**; DC **≤ −80 dBFS** |
| **W2** | H2 cubic spectrum | NOMINAL + QUIET, `g = 1`, sine input at the five amplitudes of §2.2 | `H3/H1` within **±0.3 dB** of the table; no other harmonic above **−70 dBc** |
| **W3** | H3 small-signal gain | QUIET, `g = 1`, sine at `a = 0.125` | gain **+3.52 ±0.1 dB** |
| **W4** | H4 clip limit | FULL, `g = 8` forced, sine | odd harmonics within **1.5 dB** of `1/n` for `n ≤ 11` |
| **W5** | H5/H6 bias | NOMINAL, bias swept 0…127, both blocks | `|DC|/|H2|` within **±2 dB** of 1.0 **before** the blocker; DC **≤ −70 dBFS** after it |
| **W6** | H7 folder spectrum | NOMINAL, fold swept, sine input | every `H_m` above −40 dBc within **±0.5 dB** of the Bessel form |
| **W7** | H8 fold depth | NOMINAL, fold at maximum | **`H3 > H1`** |
| **W8** | H9 fundamental null | fine sweep (1 % steps) of `a` near 2.44 | null at **`a = 2.44 ±0.05`**, depth ≥ **25 dB** (triangle) / **60 dB** (sine) |
| **W9** | AL1 alias target | saw at 55 / 110 / 440 Hz, FULL, every control position | `A_tot` **≤ −50 dBc**, `A_worst` **≤ −60 dBc** |
| **W10** | AL2 alias floor | as W9 | `A_tot` **≤ −35 dBc**, `A_worst` **≤ −45 dBc** — **hard fail** |
| **W11** | AL3 high notes | saw at 1760 Hz, FULL, every control position | `A_tot` **≤ −40 dBc**, `A_worst` **≤ −50 dBc** |
| **W12** | AL4 floor check | unshaped saw at the same amplitude | reported alongside every result; results within 3 dB of it are void |
| **W13** | AL5 fold ceiling | W9 at the top of the FOLD control | must pass W9, i.e. the ceiling is set by the measurement |
| **W14** | AL6 gating | drive/fold at a position where the shaper cannot alias | oversampler **skipped** — assert on the cycle count, not on the audio |
| **W15** | G1 level holds | saw at 110 Hz, FULL + NOMINAL + QUIET, sweep the control | output RMS within **±1.5 dB** across the sweep; **≤ 0.5 dB** between adjacent positions |
| **W16** | G2 unity at the bottom | all three levels, control at 0 | gain **1.000 ±0.1 dB**; and per harmonic within **0.1 dB** of bypass |
| **W17** | identity at MIX 0 | all three levels, any control position | output **bit-exactly equal to input** |
| **W18** | the bus is not clipped | FULL saw scaled to **4.0 full scale** on the FX bus | no output sample pinned at `±Q15_ONE`; per-harmonic gain within **0.5 dB** of the same test at 1.0 |

W17 and W18 are the two identity requirements `docs/dsp/README.md` §"Identity
requirements" demands be stated absolutely. W18 is the one that catches §1.8,
and it has to drive the bus *above* Q15 to see anything at all.

---

## 6. Known failure modes

Each written as **the symptom a player reports**, because that is the form the
bug arrives in and the spec has to connect the two ends.

### 6.1 Turning the drive up makes it louder — so everything sounds better

> *"DRIVE is amazing. I put it on everything."* — and then, a week later —
> *"Why does the patch clip as soon as I touch the drive?"*

The first report is the dangerous one. A control that adds 5 dB while it adds
harmonics cannot be evaluated by ear at all: louder is the most reliable way
to make something sound better, so the player dials in more drive than they
want and discovers it in the mix. The second report is the same fault arriving
in a form someone will file.

Causes, in the order they are likely: no makeup at all (gap 2); a makeup
calibrated at one input level and used at another (§4.2); a makeup applied
before the shaper rather than after, which changes the drive instead of the
level.

**Test:** W15 and W16. W15 catches the rise across the sweep, W16 catches the
constant offset at the bottom that W15 cannot see.

### 6.2 Turning the fold up makes it quieter

> *"The FOLD knob is a volume control past about half way."*

The mirror image, and it is intrinsic rather than accidental: folding wraps a
growing input into a fixed output range, so beyond the first fold the output
RMS **falls** — 3.3 dB over the triangle folder's range, non-monotonically
(§4.3). A player reads non-monotonic level as "the knob is broken", which is
fair.

**Test:** W15, and the makeup must be a table because the curve has a bend in
it that no formula with one parameter will follow.

### 6.3 It sounds gritty, and it detunes on high notes

> *"Chords sound dirty in a way I can't EQ out."* and
> *"It's fine on bass but up high it sounds out of tune — like there's a
> second synth slightly off."*

**Aliasing.** The second phrasing is the diagnostic one: aliased partials move
*down* when the note moves *up*, so the "second synth" tracks the keyboard
backwards. Nothing else in the instrument does that, so this report is
effectively a confirmed diagnosis before anyone opens a file.

Measured on the shipped triangle folder at `a = 2`: **−25.5 dBc at 110 Hz,
−19.6 dBc at 436 Hz, −12.5 dBc at 1750 Hz** — and −12.5 dBc is a second
instrument, not a colouration.

**Test:** W9, W10 and especially **W11**. A test run only at 110 Hz will miss
13 dB of this and report a pass.

### 6.4 One spot on the fold knob kills the note

> *"There's a dead spot about two-thirds up the FOLD knob where the note loses
> its pitch and goes hollow."*

**This is correct behaviour** and must not be "fixed": it is the first zero of
`J1` at `a = 2.4393`, where the fundamental vanishes while the harmonics do
not (§2.6). It is one of the reasons the effect exists.

It becomes a *fault* in exactly one way: if the makeup gain is driven from the
fundamental rather than from the RMS, the compensation divides by something
approaching zero and the output jumps 20 dB on one knob position. **That** is
the bug, and §4.3 forbids it by construction.

**Test:** W8 confirms the null is where theory says (which also validates the
whole drive mapping), and W15 confirms the *level* does not move through it.

### 6.5 There's a thump when I switch it on, and the meters sit off zero

> *"Every time the effect engages there's a click, and my DAW shows the
> waveform sitting above the centre line."*

**DC offset from asymmetry.** Any bias away from centre produces a DC term
locked to the second harmonic it was dialled in to get (§2.4). With no DC
blocker it reaches the output, and three separate things go wrong:

- a **click** on every engage/disengage and on every MIX move, because the
  step from 0 to the DC value is a step;
- **asymmetric headroom** — the signal is pushed toward one rail, so it clips
  on one side several dB before the other;
- **anything downstream that integrates** — the reverb tank, the delay's
  feedback loop, the comb — accumulates it.

Worse, with a bias set and **no input at all** the block emits a constant:
`shape(0 + bias)` is not zero. A silent patch is not silent.

**Test:** W5, both halves — the ratio before the blocker (which proves the
mechanism is understood) and the residual after it (which proves the fix
works). And `W5` with **no input**, which is the version that catches the
silent-patch case.

### 6.6 It's much duller than I expected, and the drive knob doesn't do much

> *"FOLD sounds like a slightly fuzzy EQ. Where's the wavefolding?"*

Two different causes with the same report:

- **The drive range never reaches the first fold.** A folder whose maximum
  drive is 1.75x only folds a signal already above 57 % of full scale, and
  folds nothing at all at normal levels — so the knob does nothing until the
  input is hot, and then only a little. This is what ships (gap 5).
- **The band-limit filter is too aggressive.** `fs/6` is 7.35 kHz and it is
  audible on bright material. It is the price of §3.3's exactness and it
  should be a *fixed* part of the block, not a knob — a variable one invites
  a player to turn it up and reintroduce the aliasing.

**Test:** W7 (`H3 > H1` at the top of the knob) separates them instantly: the
first cause fails it, the second passes it.

### 6.7 The effect gets quieter and squashier the harder the patch is driven

> *"With one voice it's great. With a four-voice chord the drive channel
> collapses."*

**A Q15 clamp on an eight-times-full-scale bus** (§1.8). Four voices reach 4.0
on the FX bus; a shaper that saturates at 1.0 is an 18 dB hard limiter, and it
sits *before* any output gain so it never shows as clipping in a rendered
file. `fm1_rack.h` records this exact fault twice already — for the comb and
for `fx_lphp1`, where the measurements are in the comment — and both
waveshapers still have it.

**Test:** W18. It must drive the bus above full scale, which no other test in
this directory does.

### 6.8 Moving the drive knob zippers

> *"You can hear the steps when I automate the drive."*

7-bit CC is 128 steps, the gain is recomputed at block rate, and a waveshaper
has no state to smooth the transition — a filter at least has integrators that
blur a coefficient change, and a memoryless shaper has nothing. **Waveshapers
are the worst case for parameter stepping in the whole instrument**, not the
best, and the instinct is the opposite.

**Requirement S5.** Drive, bias and makeup are **slewed at block rate** by a
one-pole with a time constant of about **20 ms**, and the per-sample value is
interpolated linearly across the block. The `_q8` sub-step resolution the
setters already carry (`fx_chan_set_p1_q8`, `fm1_slot_set_p1_q8`) is
discarded by both shapers today (gap 7), so the fractional part a SHIFT-held
knob produces never reaches the audio.

**Test:** automate the control 0→127 over 2 s on a held 110 Hz saw and require
no sample-to-sample output step greater than **1 % of full scale** that is not
present in the input.

---

## 7. Current implementation: known gaps

Measured 2026-10-27 against `dsp/engine/fm1_rack.h` (`fx_fold1`, `fx_drive1`,
the `FX_FOLD` / `FX_DRIVE` dispatch at both the per-sample and the block
path), `dsp/engine/fm1_slot.h` (`SL_DRIVE`, `SL_FOLD`, `fm1_slot_fold`) and
`dsp/shared/fm1_fixed.h` (`fm1_saturate`). **These are recorded, not fixed.**

**What already holds.** `fm1_saturate` is correctly odd-symmetric and computes
on the magnitude with the sign reapplied, so there is no rounding-induced DC
or second harmonic — the one thing in this area that was got right first time,
and `fm1_fixed.h` explains why. `fx_fold1`'s O(1) triangle is correct for
arbitrary input and is the right structure (§1.5); the bounded-loop version it
replaced was not. Both effects share one worker between the per-sample and the
block path, so the two cannot drift apart — the hazard `dsp/host/fx_equiv.cc`
exists to catch. `fx_quant`'s mid-tread rounding note in the same file shows
the DC-from-asymmetry mechanism of §2.4 is already understood in this codebase;
it just has not been applied to the shapers.

The task named an `FX_DRIFT` path. There is no such effect type: `fm1_route.h`
defines `FX_NONE, FX_CHORUS, FX_FOLD, FX_DRIVE, FX_WIDTH, FX_LP, FX_HP,
FX_CRUSH, FX_DELAY, FX_VERB`. "DRIFT" is a drone parameter
(`fm1_rack.h:554`), unrelated.

| # | Gap | Measured / evidence | Claim |
| --- | --- | --- | --- |
| 1 | **The documented harmonic content is wrong.** Three comments — `fm1_fixed.h` above `fm1_saturate`, `fm1_rack.h` above `fx_drive1`, `fm1_slot.h` in `SL_DRIVE` — all state "third and fifth harmonic, no second". A cubic is degree 3: **there is no fifth harmonic** until the hard clip engages. Harmless as code, actively misleading as a specification, and it is the comment anyone designing the makeup table would read first. | H5 at `a = 1.0`: **−327 dB** (the double-precision zero). First appears at `a = 1.414`: −28.6 dBc | §1.3 / H2 |
| 2 | **No gain compensation anywhere, and the bottom of the knob is +3 dB.** `FX_DRIVE` at `p1 = 0` is `fm1_saturate(x)` with `g = 1.0`, whose small-signal gain is **1.5**. Sweeping the knob on a −6 dBFS input moves the output **+2.96 → +7.89 dB**. The MIX control then crossfades a dry signal against a wet one that is up to 8 dB louder, so MIX is a level control too. Identical in `SL_DRIVE` and in the mixer's DRIVE. | +2.96 dB at p1=0, **+7.89 dB at p1=127**, 4.9 dB of rise; G1 allows ±1.5, G2 allows ±0.1 | **G1 / G2 / W15 / W16** |
| 3 | **No DC blocker on either shaper, and both have a bias control.** `fx_drive1` computes `fm1_saturate((x + bias)*g)`: with bias off centre and **no input at all**, the output is a non-zero constant. `fx_fold1` and both slot types do the same. The only DC blocker in the rack is inside the reverb (`fm1_rack.h:2071`). | by construction; `fx_drive1(0, g, bias) != 0` for any `bias != 0` | **H6 / W5 / 6.5** |
| 4 | **Both shapers clamp to Q15 on a ±8.0 bus** — an 18 dB hard clip inside a channel, before any output gain. `fx_fold1` returns `y > Q15_ONE ? Q15_ONE : y`; `fx_drive1` returns a `q15_t` from `fm1_saturate`. This is verbatim the fault the same file records for the comb and then measures and removes for `fx_lphp1` (−5.35 dB at 4x full scale, −10.92 dB at 8x), with the fix — `fx_clamp` to `FM1_FX_CEIL` — already written two functions away. | `FM1_FX_CEIL = 8*32768`; both shapers bounded at `32767` | **S1 / W18 / 6.7** |
| 5 | **`FX_FOLD` cannot fold.** `drive = Q12_ONE + p1*24` tops out at **1.744x**. At `p1 = 0` it is exactly 1.000 — a bit-exact wire for any input at or below full scale (measured: **−258 dBc** of added content, i.e. nothing). At `p1 = 127` a full-scale saw reaches `a = 1.744`, which is **`N = 0`** folds for anything below 57 % of full scale. `H3 > H1` is never reached at any setting. Meanwhile `SL_FOLD` in the very same instrument uses `1 + 3*p1/127` and reaches **4.0x**, and `SL_DRIVE` uses `1 + p1/32` and reaches **4.97x**. Three different ranges for two controls with two names. | `a_max`: FX_FOLD **1.744**, SL_FOLD **4.000**, SL_DRIVE **4.969**, FX_DRIVE **4.000** | **F1 / H8 / W7 / 6.6** |
| 6 | **No anti-aliasing of any kind, in any of the four paths.** No oversampling, no band-limited input, no ADAA. Both blocks are **below the AL2 hard floor at every useful setting**, and the folder is 20 dB below it at A6. | `A_tot` at 436 Hz: **FX_DRIVE −26.0 dBc** (g=2), **FX_FOLD −19.6 dBc** (a=2). At 1750 Hz: −19.4 and **−12.5 dBc**. AL2 requires −35 | **AL1 / AL2 / AL3 / W9–W11** |
| 7 | **The `_q8` sub-step resolution is computed and then thrown away, and nothing is slewed.** `fx_chan_set_p1_q8` stores `p1_q8` and the `FX_FOLD` / `FX_DRIVE` dispatch reads `c->p1` — the 8-bit value. So a SHIFT-held knob and a 14-bit MIDI CC both quantise to 128 steps, on the block type least able to hide a step (§6.8). `fm1_slot.h` does the same with `s->p1_q8`. | `fm1_rack.h` cases `FX_FOLD` / `FX_DRIVE`, both the per-sample and the block path, read `c->p1` only | **S5 / 6.8** |
| 8 | **`fx_fold1` reaches for `int64` and does not need to**, while `fm1_slot_fold` does the same multiply in 32 bits. One of the two is wrong about the required width and neither says which. The correct form is to clamp `x` to the bus ceiling (2^18) *before* the Q12 multiply, which bounds the product at 2^30 and makes 32 bits provably sufficient. | `fx_fold1`: `((int64_t)x * drive_q12) >> 12`; `fm1_slot_fold`: `(x * drive_q12) >> 12` | §1.9 |
| 9 | **BIAS is applied on different sides of the drive gain in different places**, so the same knob value means different things. `fx_fold1` does `x*drive + bias`; `fx_drive1` does `(x + bias)*g`; `SL_FOLD` does `x + bias` then passes `bias = 0` into `fm1_slot_fold` — i.e. before the drive. Two of the three are pre-gain and one is post-gain. Pre-gain is correct (the bias should be a property of the *signal*, so the drive scales it along with everything else); `fx_fold1` is the odd one out. | `fm1_rack.h` `fx_fold1` / `fx_drive1`; `fm1_slot.h` `SL_FOLD` case | §2.4 |
| 10 | **BIAS range is ±0.125 full scale and reaches almost nothing.** `((p2 − 64) * 64)` spans −4096…+4032 in Q15. On the folder, whose fold threshold is at 1.0 full scale, a 0.125 offset moves the fold point by 12 % and is inaudible at low drive. §1.9 asks for **±0.5**. | `(127−64)*64 = 4032 = 0.123 * Q15_ONE` | §1.9 / H5 |
| 11 | **`SL_FOLD` has a dead statement.** `fm1_slot_fold(x, g, 0)` followed by `(void)0;`. The bias is folded into `x` on the line above, so the argument is correct, but the leftover marks where something was removed and the two fold implementations have been allowed to diverge (gap 9) in the gap. | `fm1_slot.h`, `SL_FOLD` case | — |

**The three that change what a player hears**, in the order they should be
settled:

1. **Gap 6 (no anti-aliasing).** Both blocks are below the floor this document
   says is unshippable, by 9 dB on the overdrive and 15 dB on the folder, and
   by 23 dB on the folder at A6. It is also the gap with the best-value fix on
   the page: §3.3 shows one `fs/6` input filter — 48 device cycles a frame, 6 %
   of the remaining headroom — takes the overdrive to **exact zero** below the
   clip point and the folder from −19.6 to −33.4 dBc.
2. **Gap 2 (no gain compensation).** The control currently lies about its own
   effect, which is the exact fault `docs/dsp/README.md` was written to stop.
   It is 8 device cycles a frame plus an offline table.
3. **Gap 5 (the folder cannot fold).** The block named WAVEFOLDER never
   reaches `H3 > H1` at any setting of any knob, while a differently-named
   copy of it in the insert slots reaches 4x. The player-visible result is an
   effect that does not do the thing it is named after.

Gaps 4 and 1 should be settled **before** any of the three, and both are
cheap: gap 4 changes which clamp function is called, and gap 1 changes three
comments — but it is the comment a makeup table would be designed from, and a
makeup table built on "third and fifth" will be wrong in a way that is very
hard to see afterwards.
