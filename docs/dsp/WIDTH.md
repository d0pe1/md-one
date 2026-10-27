# Stereo width, panning and mono compatibility

Three separate mechanisms in this instrument make a sound wider, and they are
specified together because they cannot be judged apart. A player turns one of
them up; what reaches a mono PA, a phone speaker or a mono pedal input depends
on which one they turned. One of them survives summing untouched, one of them
is invisible in mono, and one of them destroys the signal at a list of
frequencies you can calculate in advance.

```
dsp/engine/fm1_rack.h       FX_WIDTH, the mid/side block (two call sites)
dsp/engine/fm1_drone.cc     the per-voice PAN, the mix-bus BALANCE, the HAAS line
dsp/shared/fm1_pan_table.h  constant-power pan, Q12, generated
scripts/gen_pan_table.py    the generator and the pan-law decision
dsp/engine/fm1_slot.h       why the voice slots are mono and HAAS is not in them
dsp/host/saw_probe.cc       the measurement harness section 3 extends
```

**The requirement this whole document is organised around:** this is a drone
instrument. Its output is a sustained bed, and a sustained bed is the single
worst material for a phase-cancelling widener, because there is no transient to
mask what the comb does and the ear gets several seconds to learn the new
timbre. It will be summed to mono — by a venue, by a phone, by a guitar pedal,
by a Bluetooth speaker downmixing because it only has one driver. So for every
widening technique here the specification states **exactly what survives the
sum and what cancels**, with the frequencies.

This document says what these blocks **are**. The code is judged against it.
Where the code departs from it today, that is recorded in section 5 and is not
fixed here.

---

## 1. The reference algorithms

### 1.1 Mid/side is a rotation, and mono is a projection onto one axis

Encode:

```
    M = (L + R) / 2
    S = (L - R) / 2
```

Decode, exactly:

```
    L = M + S
    R = M - S
```

The round trip is an identity by construction — substitute and the terms
cancel — and that fact is the first testable claim in section 2, because it is
the one every integer implementation gets wrong and nobody notices.

M/S is a 45° rotation of the (L, R) plane followed by a scale. Nothing is lost
and nothing is added. It is worth holding the geometric picture because it
makes the mono behaviour obvious rather than surprising:

**A mono sum is the projection onto the M axis, and the S axis is thrown
away.** Not attenuated — thrown away. `(L + R)/2 = ((M + S) + (M - S))/2 = M`,
identically, for any S whatsoever. Whatever you put in S does not arrive
quietly in mono; it does not arrive at all.

That is the whole of mono compatibility in one line, and everything below is a
consequence of it.

### 1.2 Width is a gain on S and nothing else

```
    L' = M + w*S
    R' = M - w*S
```

`w` is the width. M is untouched. Written out in terms of the inputs:

```
    L' = ((1 + w)*L + (1 - w)*R) / 2
    R' = ((1 - w)*L + (1 + w)*R) / 2
```

The second form is the cheaper one to implement and the first is the one to
think in.

| `w` | What it is | Stereo | Mono sum |
| --- | --- | --- | --- |
| **0** | **mono.** `L' = R' = M`. The S axis is zeroed before the speakers rather than by the room. | collapsed to centre | **unchanged** |
| **1** | **identity.** `L' = L`, `R' = R`, sample for sample. | untouched | **unchanged** |
| **> 1** | **S boosted.** The difference between the channels is amplified; the common part is not. | wider, louder | **unchanged** |

The right-hand column is not a simplification. **The mono sum is bit-exactly
invariant under width at every setting**, because `(L' + R')/2 = M` for every
`w`. A width control cannot make a mono listener's signal louder, quieter, or
different in any way. This is simultaneously the best and the worst thing about
it:

- **Best:** width can never cancel anything. There is no frequency at which a
  width control makes a mono listener lose a partial. It is the only widener
  here with that property.
- **Worst:** width is *completely inaudible* in mono. Everything a player gains
  by turning width past 1 lives entirely in S, and in mono S is gone. A patch
  built at `w = 2` and a patch built at `w = 1` are the **same file** in mono.

So `w > 1` does not break mono compatibility by damaging the sum. It breaks it
by tempting the player to put the interesting half of the sound somewhere the
sum cannot reach. That is the failure a player reports as *"it disappears when
I play it in mono"* (4.1), and no amount of care in the arithmetic fixes it —
only the measurement in A15 does, by showing the player where the energy is.

`w > 1` also raises the stereo level, and by a predictable amount. For an input
whose M and S are uncorrelated with powers `Pm` and `Ps`, the output power is
`2*Pm + 2*w^2*Ps`. For a fully decorrelated input (`Pm = Ps`), section 2.5
tabulates it: `-3.01 dB` at `w = 0` and `+3.92 dB` at this instrument's maximum
`w = 1.984`. **Width is a 7 dB volume control on decorrelated material and a
0 dB volume control on mono material**, which is why a width knob always sounds
like it is doing more than it is.

### 1.3 Integer form: the shift that destroys the identity

The obvious transcription is the wrong one:

```
    m  = (il + ir) >> 1;          /* floor, not round */
    sd = (il - ir) >> 1;          /* floor, not round */
    sd = (sd * w_q6) >> 6;
    wl = m + sd;  wr = m - sd;
```

`il + ir` and `il - ir` always have the **same parity** — they differ by
`2*ir`. So when the sum is odd, both shifts floor, and at `w = 1`:

```
    m + sd = (il+ir-1)/2 + (il-ir-1)/2 = il - 1
    m - sd = (il+ir-1)/2 - (il-ir-1)/2 = ir
```

The left channel is one count low and the right channel is exact. Not
occasionally — on **every sample whose L+R is odd**, which for any real signal
is half of them. Measured over 200,000 uniformly random stereo samples at
`w = 1`: the right channel is exact on 100 % of samples, the left channel is
`-1 LSB` on **50.0 %** of them, mean error `-0.5004 LSB`. That is a
**-96.3 dBFS DC offset on the left channel only**, and a 0.5 LSB L/R asymmetry
that did not exist in the input.

This is `FILTER.md` §1.7's rule — *round on the way out, never floor* — arriving
in a block that does not look like it has an "out". It is also the reason a
`within 1 LSB` identity test is not an identity test (5, gap 1).

**The fix is one shift, not two, and it is cheaper than what is there.** Carry
the mid and side at double scale and halve once at the end:

```
    sum  = il + ir;                       /* 2*M */
    dif  = ((il - ir) * w_q6) >> 6;       /* 2*w*S  -- exact when w_q6 == 64 */
    wl   = (sum + dif) >> 1;
    wr   = (sum - dif) >> 1;
```

At `w_q6 = 64` the multiply-then-shift is exact, so `dif = il - ir`, so
`wl = (2*il) >> 1 = il` and `wr = ir`, **bit for bit, for every input including
negatives**. One shift per channel instead of two, one multiply instead of one,
and the identity falls out rather than being hoped for. Range: the bus ceiling
is `FM1_FX_CEIL = 8.0 = 262144`, so `sum` reaches 2^19 and
`(il - ir) * 127` reaches 2^26 — comfortably inside int32, no 64-bit product
and no division anywhere.

This is stated here as the shape a correct implementation has. It is **not**
applied in section 5.

### 1.4 Pan laws

A pan control places **one mono signal** between two speakers by giving each a
gain. Write the knob as `p` in `0..1`, `0` hard left, `0.5` centre, `1` hard
right. Three laws are in common use and they differ only in what they hold
constant.

| Law | `gL` | `gR` | Level at centre, per channel | Stereo power at centre | **Mono sum at centre** |
| --- | --- | --- | --- | --- | --- |
| **Linear** | `1 - p` | `p` | 0.500 = **-6.02 dB** | **-3.01 dB** | **0.00 dB** |
| **Constant power (sin/cos)** | `cos(p*pi/2)` | `sin(p*pi/2)` | 0.7071 = **-3.01 dB** | **0.00 dB** | **+3.01 dB** |
| **-4.5 dB compromise** | `sqrt((1-p)*cos(p*pi/2))` | `sqrt(p*sin(p*pi/2))` | 0.5946 = **-4.52 dB** | **-1.51 dB** | **+1.51 dB** |

All three are normalised so that hard over is exactly 1.000 into the near
channel and exactly 0.000 into the far one. Every figure in the last three
columns is relative to a hard-panned voice.

**The two columns on the right are the whole argument, and they point in
opposite directions.**

- In **stereo**, two speakers at different positions are heard as **powers**
  that add: `gL^2 + gR^2`. Linear holds `gL + gR` constant instead, so its
  power dips 3.01 dB in the middle — a sound gets quieter as it crosses the
  centre, which is the fault this instrument shipped. Measured on a bare CSAW
  voice at LEVEL 127 before the fix: **-9.1 dBFS centred against -3.7 dBFS hard
  left**, 5.4 dB of a theoretical 6.02.
- In **mono**, the two channels are added as **amplitudes**: `gL + gR`. Now
  constant power is the one that misbehaves, by exactly the same 3.01 dB in the
  other direction — a centred sound is 3 dB **louder** in the mono sum than the
  same sound panned hard over.

**There is no law that is flat in both.** The -4.5 dB compromise is the
geometric mean of the other two and splits the error evenly: ±1.51 dB each way
instead of ±3.01 dB one way.

#### The decision

**This project uses the constant-power sin/cos law for the per-voice PAN, and
accepts the +3.01 dB mono-sum centre bulge as a stated, bounded, measured
property rather than an unknown.**

The reasons, in order:

1. **The stereo error is the one the player meets.** Turning PAN is something
   you do while listening; the mono sum is something that happens later, to
   somebody else, once. A law that makes the instrument dip as the knob crosses
   centre is wrong every single time the knob is touched.
2. **The centre is where this instrument lives.** A drone bed sits at or near
   centre and stays there. Under linear that was the *quietest* place on the
   knob, which is the worst possible place to spend 3 dB. Under constant power
   the mono penalty falls on *hard-panned* material, which on a drone synth is
   the exception and is usually a deliberate stereo gesture that the player
   already knows will not read in mono.
3. **The mono error is benign in direction.** Centre is +3 dB, not -3 dB. A
   mono sum that is slightly hot at the centre is recoverable by one fader; a
   mono sum with a hole in the middle of the pan sweep is not recoverable at
   all without re-panning.
4. **Nothing cancels either way.** This is the point that separates pan from
   Haas entirely. A pan law is a pair of *positive real gains*. Summing L and R
   can never produce a null at any frequency, however the law is shaped —
   the worst a wrong pan law can do is 3 dB of level. See 1.7 for what the
   alternative costs.

**The -4.5 dB law is the documented alternative**, and the condition under
which it becomes the right answer is stated so the decision can be revisited
with evidence rather than taste: *if the mono-sum level of a voice is ever
required to hold to better than ±1.5 dB across the pan sweep* — a broadcast
delivery spec, or a mono-summed send feeding something level-dependent like a
compressor or the EMC-style fulfilment of a downstream gate — then -4.5 dB is
the law and claim P3's target moves from +3.01 dB to +1.51 dB. It costs one
more 128-entry Q12 table (256 bytes) from the same generator, because
`sqrt(lin * cp)` is still a pure function of the knob and still decided once
per voice per block.

#### Why a table, and why one table

`sqrt` and the transcendentals do not exist on the target and the law is
decided **once per voice per block**, not per sample. So it is a 128-entry
Q12 table, 256 bytes:

```
    fm1_pan_q12[i] = round(4096 * sin((i/127) * pi/2)),  clamped to 4096

    right = fm1_pan_q12[pan]
    left  = fm1_pan_q12[127 - pan]
```

One table serves both channels because `cos(x) = sin(pi/2 - x)` — the left gain
is the same curve read backwards. That is only true because the law is
symmetric, and a -4.5 dB table would have the same property for the same
reason.

#### The centre problem on a 128-step knob

A 0..127 knob has **no centre**. The true centre is 63.5. Reading
`left = table[127 - pan]`, `right = table[pan]` at `pan = 64` gives
`gL = 2878`, `gR = 2914` in Q12 — an image offset of **+0.108 dB to the right**.
Power sum `-0.0008 dB`, so the law itself is intact; the image is simply half a
step off centre. The interaural level difference threshold is around 1 dB, so
0.108 dB is inaudible, but it is a *bias* and not a *noise* — it is the same
sign on every voice, so four centred voices are all 0.108 dB right, not
averaged out. It is recorded in section 5 and bounded by claim P2.

### 1.5 A bus gets a BALANCE, not a pan

The per-voice PAN and the mix-bus PAN are **different operations with the same
name on the panel**, and the specification has to say so because using the
wrong one is silent and plausible.

- A **voice** is one mono signal being *placed*. Constant power is correct:
  0.707 either side at centre, and the perceived position moves smoothly.
- A **mix bus** already carries a stereo image — several voices, already
  panned. Running that through a constant-power pan law would cost it 3.01 dB
  for the crime of sitting in the middle, and worse, it would *squash the image
  it is carrying* by applying a position to something that already has one.

A bus therefore gets a **balance**: unity at centre, and the side you turn away
from is attenuated.

```
    gL = (p <= centre) ? 1.0 : (1 - p) / (1 - centre)
    gR = (p >= centre) ? 1.0 : p / centre
```

Balance is **perfectly mono-compatible in level at centre** — it is the
identity there — and it degrades to a simple attenuation off centre. It
cannot cancel anything either, for the same reason pan cannot: positive real
gains.

### 1.6 Haas / delay-based widening

Delay one channel by a few milliseconds and the image moves toward the
*earlier* one, far more strongly than the tiny level difference would suggest.
Three regimes, by delay `T`:

| `T` | What the ear does | Name |
| --- | --- | --- |
| **0 – ~1 ms** | Interaural time difference. The image moves continuously toward the earlier channel and reaches full lateralisation at about 0.6–1 ms. | ITD / summing localisation |
| **~1 – 30 ms** | The two arrivals **fuse** into one event, localised at the earlier channel, but the later one still contributes loudness, spaciousness and timbre. | **precedence effect** (law of the first wavefront / Haas effect) |
| **> ~30 ms** (music) | Fusion breaks. The late copy is heard as a separate event. | echo / slapback |

The attraction is obvious: the image widens and **nothing is taken away**. A
pure delay is an all-pass. Each channel on its own has exactly the spectrum it
had, to the last LSB. No filter, no EQ, no level change. In stereo, a Haas
widener is free.

It is not free. The bill arrives at the summing junction.

### 1.7 What a Haas delay becomes on a mono sum: a comb filter

With `L(t) = x(t)` and `R(t) = x(t - T)` — one channel delayed, the other not,
which is exactly what this instrument does — the mono sum is

```
    y(t) = (x(t) + x(t - T)) / 2
```

whose transfer function is

```
    H(f) = (1 + e^(-j*2*pi*f*T)) / 2
    |H(f)| = |cos(pi * f * T)|
```

That is a **comb filter**, and it is the destructive kind: the nulls are
**exact and total**, not partial.

```
    notches at      f = (2k + 1) / (2T),   k = 0, 1, 2, ...
    FIRST NOTCH     f1 = 1 / (2T)
    notch spacing   1 / T  =  2 * f1
    peaks (0 dB) at f = k / T
```

**`f1 = 1/(2T)` is the number that decides whether a Haas setting is
acceptable**, because everything else follows from it: the spacing is `2*f1`,
and the number of complete nulls inside the audio band is about `20000/(2*f1)`.

This instrument's HAAS control is bipolar about knob 64 and maps each click to
**20 samples** at 44.1 kHz. The resulting delays and their first notches:

| Knob | Clicks off centre | Delay, samples | `T` | **First notch `f1`** | Spacing | Nulls below 20 kHz |
| --- | --- | --- | --- | --- | --- | --- |
| 65 / 63 | 1 | 20 | 0.454 ms | **1102.5 Hz** | 2205 Hz | 9 |
| 66 / 62 | 2 | 40 | 0.907 ms | **551.2 Hz** | 1102 Hz | 18 |
| 69 / 59 | 5 | 100 | 2.268 ms | **220.5 Hz** | 441 Hz | 45 |
| 74 / 54 | 10 | 200 | 4.535 ms | **110.2 Hz** | 220 Hz | 90 |
| 84 / 44 | 20 | 400 | 9.070 ms | **55.1 Hz** | 110 Hz | 181 |
| 104 / 24 | 40 | 800 | 18.14 ms | **27.6 Hz** | 55 Hz | 362 |
| 127 | 63 | 1260 | 28.57 ms | **17.5 Hz** | 35 Hz | 571 |
| 0 | 64 | 1280 | 29.03 ms | **17.2 Hz** | 34.5 Hz | 580 |

Read that table as the specification's verdict on the technique:

**There is no mono-safe setting of HAAS other than off.** The *very first
click* already puts a total null at 1102 Hz, 3307 Hz, 5512 Hz and six more.
By five clicks the first null is at 220 Hz — inside the fundamental region of
every note this instrument plays — and by the top of the knob there are 580
complete nulls across the band, which is not a filter any more, it is a
statistical loss of half the energy with a texture on it. That texture is what
a player calls *hollow*, *phasey*, *like it's in a pipe*, or *small* (4.2).

This is not an argument for deleting the control. It is an argument for
**stating what it costs, defaulting it to off, and giving the player a way to
hear the sum**. Compare the three mechanisms directly:

| Technique | Stereo effect | **What the mono sum loses** |
| --- | --- | --- |
| **Pan** (amplitude) | places the source | nothing cancels; level changes by at most 3.01 dB |
| **Width** (M/S) | widens / narrows | nothing at all — the sum is bit-exactly invariant |
| **Haas** (delay) | widens, strongly, with no timbre cost in stereo | **total nulls at `(2k+1)/(2T)`** — up to 580 of them |
| **Detune + pan** (1.8) | widens, moving | nothing cancels; the beating survives intact |

### 1.8 Decorrelation by detune: the widener that survives summing

The instrument's fourth widening mechanism is not labelled as one. SPREAD fans
the voices apart in pitch, each voice runs its own DRIFT from its own seed, and
PAN places them. Two voices a few cents apart, panned apart, beat against each
other, and the drift keeps the beat moving.

This is **decorrelation by frequency rather than by phase**, and it is the only
technique here that is both wide in stereo and fully intact in mono:

- In stereo, `L` and `R` carry genuinely different signals, so the correlation
  coefficient is low and the image is wide and alive.
- In mono, `M = (L + R)/2` is the sum of two detuned oscillators, which is
  **what a detuned pair sounds like**. The beating is preserved exactly. There
  is no frequency at which anything cancels, because the two sources are never
  the same signal at any instant — the cancellation a comb filter produces
  requires a signal and a *delayed copy of itself*.

**This is the technique to reach for first.** It costs nothing in mono, it is
already implemented, and it is why the GLOBAL page deliberately has no
BINAURAL control: two detuned voices panned apart already do the job, and the
drift already keeps it moving.

### 1.9 Fixed-point requirements

| Quantity | Format | Why this and not less |
| --- | --- | --- |
| width `w` | Q6 (`0..127`, 64 = unity) | 64 must map to exactly 1.0, and `(x * 64) >> 6 == x` exactly, which is what makes the identity free |
| pan gains | Q12 (4096 = unity) | the law's smallest step near the ends is 51 counts; Q8 would quantise the centre region to 4 distinct gains and make the pan knob a staircase |
| M/S intermediates | the bus's own int32, 2× scale | halving once at the end, not twice in the middle (1.3) |
| Haas line | int16, `>= 1280` entries | 1280 samples is 29.0 ms at 44.1 kHz; the line is read before it is written so it needs no guard entry, but it **must not re-quantise or limit** (5, gap 3) |
| pan / width products | int32 | worst case `262144 * 127 = 2^25.0` and `4096 * 262144 = 2^30` — both inside int32, **no 64-bit product and no division anywhere in these blocks** |

**Round on the way out, never floor.** Section 1.3 is the whole argument; it is
restated here because a stereo block floors *per channel* and the result is not
a symmetric dither-like error, it is a DC offset on one channel and an L/R
imbalance — which is to say, it is an *imaging* error, which is precisely what
this block exists to control.

---

## 2. Expected behaviour

Every claim is a number, and section 3 says how to measure it.

Throughout, `w` is the width as a real number (`w = p1/64`), and `p` is the pan
knob normalised to `0..1`.

### 2.1 The identities

**Claim W1 (the width identity).** At `w = 1` the block is a **bit-exact
identity**: `L' == L` and `R' == R` for every sample, for every input in the
bus's full range including the negative rail. Tolerance: **zero**. Not one LSB,
not "within rounding" — zero.

This is `README.md`'s *"a dry path is an identity"* applied to a block whose
unity point is in the middle of the knob instead of at the end. It is stated
first because it is the cheapest claim here to test, the easiest to get wrong,
and because a tolerance of 1 LSB on it hides a 50 %-of-samples error (1.3).

**Claim W2 (a centred source stays centred).** If `L == R` on every sample,
then `L' == R'` on every sample, **at every width setting including the
extremes**. Tolerance: **zero**. `S = 0` going in, so no width can create a
difference out of nothing; a block that fails this is manufacturing an image.

**Claim W3 (width 0 is mono).** At `w = 0`, `L' == R'` on every sample,
exactly. A hard-panned source — all of its energy in one channel — comes out at
**-6.02 dB in both channels**, which is the correct M/S answer and not a bug:
`M = (x + 0)/2 = x/2`.

**Claim W4 (the mono sum is invariant under width).** `(L' + R')/2` is
**identical at every width setting**, bit for bit, including `w = 0` and
`w = 1.984`. Tolerance: **zero**, and this is an equality between measurements
rather than against a reference, so there is nothing to interpret.

W4 is the central mono-compatibility guarantee of the width control and it is
why width is the *safe* widener. A test that reports a mono-sum level change
with width has found a real fault — almost certainly a missing or asymmetric
rounding (1.3), since the exact arithmetic cannot produce one.

### 2.2 Pan

**Claim P1 (constant power across the sweep).** `10*log10(gL^2 + gR^2)` shall
be **0.00 dB at every knob position**, tolerance **±0.05 dB**. The generated
table achieves **±0.0013 dB**, so this tolerance is about 40× looser than the
implementation and exists to catch a law change, not quantisation.

**Claim P2 (the image is centred at the centre).** At the nominal centre
position, `|20*log10(gR/gL)|` shall be **≤ 0.25 dB**. Today: **0.108 dB**
(1.4). The bound is set at the audible threshold for an interaural level
difference, not at zero, because a 128-step knob has no exact centre.

**Claim P3 (the mono-sum bulge is exactly the law's, and no worse).**
`20*log10(gL + gR)` relative to hard over shall be **+3.01 dB at the centre**
and shall fall **monotonically to 0.00 dB at either end**, tolerance
**±0.10 dB** at every position. This claim does not say the bulge is small. It
says the bulge is *exactly the constant-power law's bulge* — if a measurement
reads +4 dB or +2 dB, the law has been corrupted somewhere between the table
and the output, which no stereo measurement would have caught.

**Claim P4 (the ends are exact).** At knob 0: `gL = 1.0000`, `gR = 0.0000`. At
knob 127: `gL = 0.0000`, `gR = 1.0000`. Exactly, not approximately. A voice
panned hard must neither lose level to the law nor leak into the far channel.

**Claim P5 (no dead steps).** Every adjacent pair of knob positions shall
change `20*log10(gR/gL)` by a non-zero amount, across the whole knob. Near the
ends the sin/cos law's *ratio* moves fastest, so a table that saturates early
shows up here.

**Claim P6 (a mono voice is as loud as a centred one).** With the per-voice
MONO switch on, the voice's level shall equal its level at PAN centre within
**0.10 dB**. MONO must *override* the pan knob by reading the table at centre,
not by branching to its own constants — that branch is how MONO once made a
voice 3 dB quieter than the centred one it was supposed to match.

**Claim P7 (a bus is a balance).** At the mix-bus centre position, `gL` and
`gR` shall both be exactly **1.0000** — the bus pan at centre is the identity.
Off centre, the near channel stays at 1.0000 and only the far channel
attenuates. A bus pan that measures 0.707 at centre has had the voice law
applied to it and is squashing the image it carries.

### 2.3 Haas

**Claim H1 (the delay is what the knob says).** The measured inter-channel
delay shall be **exactly `20 * |knob - 64|` samples**, ±0 samples, with the
*left* channel delayed for knob < 64 and the *right* for knob > 64. Being
integer samples, there is no interpolation and no excuse for an error.

**Claim H2 (each channel on its own is untouched).** A delay is an all-pass.
With HAAS at any setting, **each output channel's spectrum shall match the same
channel with HAAS off to within 0.01 dB at every harmonic**, and its peak level
shall match within **0.05 dB**. This is the claim that justifies the control at
all — *"the image widens without the tone changing"* — and it is the claim
anything in the delay path that limits, re-quantises or filters will break.

**Claim H3 (headroom symmetry).** With the bus driven to **4.0 full scale**
(four voices at level, which this bus is explicitly built to carry at
`FM1_FX_CEIL = 8.0`), the two output channels' peak levels shall agree within
**0.10 dB**. A delay line narrower than the bus clips one channel and not the
other, and the symptom is an image that lurches sideways when the player digs
in (4.6).

**Claim H4 (the mono sum matches the closed form).** Summed to mono, the
measured gain at frequency `f` shall equal

```
    20 * log10( |cos(pi * f * T)| )          T = 20*|knob-64| / fs
```

relative to the mono sum with HAAS off, within **±0.5 dB** at every harmonic
whose predicted value is above **-30 dB**; and at every harmonic within 1 % of
a predicted notch the measured value shall be **below -40 dB**.

H4 is not a quality claim. It is the claim that *the comb is the comb the
formula predicts*, so that the table in 1.7 can be trusted as the basis for a
player-facing warning and for the default.

**Claim H5 (no dropout when the knob moves).** Moving HAAS by one click shall
not silence either channel for more than **64 samples (1.5 ms)**, at any
position, including across the centre detent. Today, crossing centre zeroes the
whole line and costs up to **1280 samples (29 ms)** of one channel (5, gap 4).

**Claim H6 (default off).** HAAS shall default to the centre detent — no delay
— and the centre detent shall be a true bypass, not a zero-length delay with a
line still in circuit.

### 2.4 Width: correlation

The inter-channel correlation coefficient is the one number that says *how
wide* in a way a level meter cannot:

```
    r = E[L'*R'] / sqrt(E[L'^2] * E[R'^2])
```

Measured on a **fully decorrelated, equal-power** input (section 3.2 specifies
one exactly), the closed form is `r = (1 - w^2)/(1 + w^2)`:

**Claim W5.** At each setting, `r` shall be:

| `p1` | `w` | **expected `r`** | tolerance |
| --- | --- | --- | --- |
| 0 | 0.0000 | **+1.000** | ±0.002 |
| 16 | 0.2500 | **+0.882** | ±0.02 |
| 32 | 0.5000 | **+0.600** | ±0.02 |
| 48 | 0.7500 | **+0.280** | ±0.02 |
| 64 | 1.0000 | **0.000** | ±0.002 |
| 80 | 1.2500 | **-0.220** | ±0.02 |
| 96 | 1.5000 | **-0.385** | ±0.02 |
| 112 | 1.7500 | **-0.508** | ±0.02 |
| 127 | 1.9844 | **-0.595** | ±0.02 |

The two tight bounds are the ones that are exact by construction: `w = 0` must
give `r = +1` to the last bit (W3) and `w = 1` must reproduce the input's own
correlation, which for this excitation is 0.

A **negative** `r` is the honest signature of `w > 1`: the channels are now
partly anti-phase, which is what "wider than the source" means and what the
mono sum discards.

### 2.5 Width: level

**Claim W6 (stereo level).** On the same decorrelated excitation, total output
power relative to input shall be:

| `p1` | `w` | **stereo power** | **mono-sum power** |
| --- | --- | --- | --- |
| 0 | 0.0000 | **-3.010 dB** | **0.000 dB** |
| 32 | 0.5000 | **-2.041 dB** | **0.000 dB** |
| 64 | 1.0000 | **0.000 dB** | **0.000 dB** |
| 96 | 1.5000 | **+2.109 dB** | **0.000 dB** |
| 127 | 1.9844 | **+3.925 dB** | **0.000 dB** |

Tolerance **±0.10 dB** on the stereo column; the mono column is claim W4 and
its tolerance is **zero**.

The two columns next to each other are the document in miniature. **A width
knob swings the stereo level by 6.9 dB and the mono level by nothing at all.**
Any player impression that width is "adding body" is, in mono, entirely false,
and the gap between the columns is the size of the disappointment waiting at
the mono PA.

### 2.6 The mono-risk readout

**Claim W7.** The acceptance harness shall report, per harmonic, the
**side-to-mid ratio** `20*log10(|S_n| / |M_n|)`, and shall **flag** any
harmonic below **300 Hz** whose ratio exceeds **+6 dB**.

This is a reporting requirement, not a pass/fail, and it is the only thing in
this document that addresses the failure mode in 4.4 — *"turning width up makes
the bass vanish"*. Nothing is wrong with the width block when that happens. The
low end was in S, S is not in the mono sum, and no arithmetic can rescue it.
The only defence is to **show the player where the energy is before they commit
to the patch**, and `S/M` per harmonic is that picture. Low frequencies are
singled out because the ear's localisation of them is poor, so a player gets
very little stereo benefit from bass in S and loses all of it in mono: it is
the worst trade in the instrument and the easiest one to make by accident.

---

## 3. The acceptance test

One additive sawtooth measures the whole of this against a reference that is
**known exactly rather than estimated**: harmonic `n` of an ideal saw is at
amplitude exactly `1/n`. For a stereo block that buys something a level meter
cannot give — **summing L and R to mono and reading each harmonic shows exactly
which frequencies cancel and by how much.** A mono-sum *level* reading cannot
distinguish "3 dB quieter everywhere" from "half the comb teeth are at
negative infinity", and those are different instruments.

`dsp/host/saw_probe.cc` implements the mono harness and its four
trustworthiness rules; everything below is written to be implementable from
this text alone.

### 3.1 The stereo extension

The existing probe is `double in -> double out`. A stereo block needs
`(double, double) -> (double, double)`, with the same guarantees:

```
    typedef void (*saw_block2_fn)(double il, double ir,
                                  double *ol, double *or_, void *ctx);
```

and four measurements per run instead of one: the **left** spectrum, the
**right** spectrum, the **mono sum** `(L+R)/2` spectrum, and the **side**
`(L-R)/2` spectrum. All four come from the same captured pair of buffers and
the same Goertzel bins, so there is no extra pass and no risk of the four
disagreeing about which window they measured.

**Self-check first, and now there are three.** Before reporting anything:

1. a stereo **pass-through**: all four spectra must read their predicted values
   to within **0.001 dB** — L and R at 0.000 dB, mono sum at 0.000 dB, side
   spectrum at the floor;
2. a constant **0.5×** block: L, R and mono sum at **-6.0206 dB** everywhere;
3. a **channel swap**: L and R spectra exchange exactly, mono sum unchanged,
   side spectrum inverts. This third one is new and it is the one that catches
   an L/R mix-up in the harness itself — which, in a document about imaging,
   would invalidate every number in it.

A tool that has not been pointed at a known path is a number generator, not
evidence.

### 3.2 The excitations

Four, and each exists because the others cannot do its job.

**E1 — the correlated saw (the mono-compatibility excitation).** The same
additive saw in both channels: `L = R = sum over n of sin(2*pi*n*f0*t)/n`,
truncated at `n <= floor(0.45*fs/f0)`, peak-normalised to 1.0 with the scale
recorded. `S = 0` identically. This is the excitation for everything to do with
Haas and with W2, because it is the worst case for phase cancellation: a signal
and a delayed copy of *itself* is the only thing a comb filter can act on.

**E2 — the quadrature saw pair (the decorrelation excitation).**

```
    L = sum over n of sin(2*pi*n*f0*t) / n
    R = sum over n of cos(2*pi*n*f0*t) / n
```

Same amplitudes, same harmonics, 90° apart. Over a whole number of periods
`E[L*R] = 0` **exactly**, and `E[L^2] = E[R^2]`, so `Pm = Ps` exactly and the
closed forms in W5 and W6 are exact rather than statistical. It is fully
deterministic and reproducible, which a noise source is not, and it carries
known harmonic amplitudes, which a noise source also does not. This is the
excitation for every width claim.

**E3 — the panned saw.** One additive saw through the pan law at knob position
`p`. Used for P1–P7: all the pan claims are about a pair of gains, and the saw
is here so that the gains are measured *through the engine's actual signal
path* rather than read out of the table.

**E4 — the side-loaded saw.** `L = +saw`, `R = -saw` — a signal that is
**entirely S and has no M at all**. Its mono sum is exactly zero at every
frequency. This is the probe for 4.1 and 4.4: it is the signal that completely
disappears in mono, and having it in the suite as a named, expected,
`-infinity dB` result is what keeps "it vanished in mono" a *measured property*
rather than a surprise.

All four follow the existing rules without exception: **additive**, never a
ramp; a **whole number of periods** in the analysis window
(`periods = round(65536*f0/fs)`, `window = round(periods*fs/f0)`,
`f0_exact = fs*periods/window`); **two settling passes** discarded before the
third is measured; **read per harmonic, never total energy**, except where a
claim is explicitly about total energy (W6).

### 3.3 Drive level

**One level, FULL: peak 31128 (0.95 FS)** — for everything except H3.

These blocks are linear and have no resonance, so the two-level regime the
filter needs does not apply. One exception, and it is the point of the claim:

- **H3 (headroom symmetry) must be measured at bus level 4.0 full scale**, i.e.
  `131072`, not at 0.95 FS. The asymmetry it is looking for only exists *above*
  Q15, because it is caused by one channel passing through a Q15 limiter that
  the other does not meet. A test run at 0.95 FS measures nothing and passes.

**Discard any harmonic measured below -75 dB relative to its input level**,
except where the claim predicts a null — in which case `below -40 dB` is the
pass condition and the exact figure is quantisation, not comb depth, and must
be reported as such rather than printed as a number.

Always report the peak seen at the bus boundary alongside the result. If a
channel reaches `FM1_FX_CEIL` the measurement is invalid and must say so.

### 3.4 Fundamentals, and the notch-locked trick

| `f0` | Harmonics | Use |
| --- | --- | --- |
| **55.0 Hz** | 360 | the primary run for width, pan and correlation |
| **440.0 Hz** | 45 | the fast regression, for a commit hook |
| **notch-locked** (below) | varies | the Haas comb, where the answer is exact |

For the Haas comb there is a choice of `f0` that turns an interpolated
measurement into an exact one. Pick

```
    f0 = fs / (2 * hd * m)        m a positive integer
```

Then harmonic `n` sits at `n*fs/(2*hd*m)` and

- `n/m` an **odd** integer → the harmonic lands **dead on a notch**: predicted
  gain is exactly **-infinity**;
- `n/m` an **even** integer → dead on a peak: predicted gain exactly
  **0.000 dB**;
- otherwise → `20*log10(|cos(pi*n/(2*m))|)`, a closed form with no
  interpolation anywhere.

**Worked, for one click off centre (`hd = 20`):** `m = 10` gives
`f0 = 44100/400 = 110.25 Hz`. This also satisfies the whole-periods rule
*exactly*: `periods = round(65536*110.25/44100) = 164`,
`window = round(164*44100/110.25) = 65600`, `f0_exact = 44100*164/65600 =
110.25 Hz` — no nudge at all. So the test reads:

> at `f0 = 110.25 Hz`, HAAS at knob 65, the mono sum must be **below -40 dB**
> at harmonics **10, 30, 50, 70, 90, …** and **0.000 ±0.3 dB** at harmonics
> **20, 40, 60, 80, …**

No tolerance band on a curve, no interpolation, no argument.

**For the deep settings** `hd` is too large for that form to give a usable `f0`
(at `hd = 1280`, `m = 1` already puts `f0` at 17.2 Hz). Use instead

```
    f0 = (2j + 1) * fs / (2 * hd)        j a small non-negative integer
```

which puts **every odd harmonic on a notch and every even harmonic on a peak**.
For `hd = 1280`, `j = 1` gives `f0 = 3*44100/2560 = 51.680 Hz`, with 384
harmonics below `0.45*fs` — 192 exact nulls and 192 exact peaks in a single
pass, which is the clearest single picture of what the top of the HAAS knob
does to a mono listener that this harness can produce.

### 3.5 Pass/fail

Every sweeping test runs the full knob (0…127, step 1; step 4 for the fast
run) and **fails on any single position**. An average across the knob hides
exactly the faults this is looking for.

| # | Claim | Excitation | Procedure | Pass |
| --- | --- | --- | --- | --- |
| **A1** | W1 identity | E2 | `p1 = 64`, compare output to input **sample by sample** over the whole window, both channels | **every sample equal**; count of differing samples must be **0**, and the per-channel mean error must be **0.0000 LSB** |
| **A2** | W2 centred stays centred | E1 | every `p1` in 0…127 | `L'[i] == R'[i]` for every `i`, every `p1` |
| **A3** | W3 width 0 is mono | E2 | `p1 = 0` | `L'[i] == R'[i]` exactly; and on a hard-panned saw, both channels read **-6.02 ±0.05 dB** per harmonic |
| **A4** | W4 mono-sum invariance | E2 | capture `(L'+R')/2` at every `p1` in 0…127; compare each to the `p1 = 64` capture | **bit-identical** at every `p1`. Per-harmonic deviation must be **0.000 dB**, not "within tolerance" |
| **A5** | W5 correlation | E2 | `r` over the analysis window at `p1 ∈ {0,16,32,48,64,80,96,112,127}` | the table in 2.4, **±0.02** (**±0.002** at `p1` 0 and 64) |
| **A6** | W6 stereo level | E2 | sum of measured harmonic **powers**, both channels, same `p1` set | the table in 2.5, **±0.10 dB** |
| **A7** | W7 mono-risk readout | E2, then the live patch | per-harmonic `20*log10(|S_n|/|M_n|)` | **reports**; flags any harmonic below 300 Hz above **+6 dB**. Informational — never fails the build |
| **A8** | the S-only null | E4 | mono sum, per harmonic | every harmonic **below -75 dB**. A non-zero mono sum from an all-S input means the encode or the summing junction is asymmetric |
| **A9** | P1 constant power | E3 | `10*log10(gL^2+gR^2)` from the measured per-harmonic levels, knob 0…127 | **0.00 ±0.05 dB** at **every** position |
| **A10** | P2 / P3 / P4 pan image and sum | E3 | at each knob: L/R ratio, `20*log10(gL+gR)`, and the two ends | centre ratio **≤0.25 dB**; sum **+3.01 ±0.10 dB** at centre falling monotonically to **0.00 dB** at the ends; ends exact to **±0.01 dB** and the far channel at the measurement floor |
| **A11** | P5 no dead steps | E3 | successive differences of `20*log10(gR/gL)`, knob 0…126 | every step **non-zero** |
| **A12** | P6 / P7 MONO and bus balance | E3 | MONO on vs PAN centre; bus pan at centre | within **0.10 dB**; bus centre gains **1.0000 ±0.0005** both channels |
| **A13** | H1 delay length | E1, impulse | cross-correlate L against R, knob 0…127 | lag **exactly `20*|knob-64|`** samples, correct sign, **±0** |
| **A14** | H2 per-channel transparency | E1 | each channel's own spectrum, HAAS on vs off, at knob ∈ {65, 69, 84, 104, 127, 0} | **≤0.01 dB** at every harmonic; peak within **0.05 dB** |
| **A15** | H3 headroom symmetry | E1 at **4.0 FS** | peak of each output channel, knob ∈ {0, 65, 127} | the two channels within **0.10 dB** |
| **A16** | H4 the comb | E1 at notch-locked `f0` (3.4) | mono sum per harmonic vs `20*log10(|cos(pi*f*T)|)`, knob ∈ {65, 69, 84, 104, 127} | **±0.5 dB** where predicted above -30 dB; **below -40 dB** at every predicted notch |
| **A17** | H5 no dropout | E1 | step the knob by one click at every position including across centre; measure the longest run of samples below the measurement floor in either channel | **≤64 samples** |
| **A18** | H6 default off | — | the shipped default, and the centre detent | HAAS default is the centre detent; at centre the output is **bit-identical** to HAAS compiled out |

A1, A4 and A13 are **equality** tests with no tolerance at all, and that is
deliberate. Each of them is cheap, each is catastrophic to get wrong, and a
tolerance on any of them would have let the fault in gap 1 ship — which it did.

---

## 4. Known failure modes

Each written as **the symptom a player reports**, because that is the form the
bug arrives in and the spec has to connect the two ends.

### 4.1 Everything interesting is in S

> *"It sounds enormous on my headphones and then it basically disappears when
> the PA sums it to mono. Half the patch isn't there."*

The mono sum is `M` and nothing else (1.1). Anything the player built into the
side channel — a wide pad, an anti-phase layer, a hard-panned pair of detuned
voices that happen to be near-inverted — is not attenuated in mono, it is
**gone**. Width at `w > 1` makes this worse not by damaging the sum but by
making the stereo version so much more satisfying that the player stops
checking.

**Test:** A7 (the `S/M` readout) and A8 (the all-S null as a named, expected
result). Neither can fail the build, and that is the point: the arithmetic is
correct. What is needed is a number in front of the player before they commit.

### 4.2 Comb filtering from Haas on the sum

> *"On my phone it sounds hollow, like it's coming out of a pipe."* or
> *"It's thin and phasey through the house PA but fine in my headphones."*

1.7, and the table there is the whole diagnosis. One click of HAAS puts total
nulls at 1102, 3307 and 5512 Hz. Five clicks puts the first null at 220 Hz,
inside the fundamental region. The top of the knob puts **580 complete nulls**
below 20 kHz, spaced 34.5 Hz apart, which removes something like half the
energy with a periodic texture that the ear reads as a resonant tube.

The distinguishing feature — and the reason this one gets found late — is that
**every stereo measurement of the Haas path passes.** Each channel is an
all-pass; levels are correct; the image really is wider. The fault is only
visible at the summing junction, which is in somebody else's building.

**Test:** A16, at notch-locked `f0` so the nulls are exact and not interpolated.
And A14 alongside it, so the report says plainly *"each channel is perfect and
the sum has 580 holes in it"* rather than leaving the reader to assume
something must be broken upstream.

### 4.3 The pan law is not constant power

> *"There's a dip in the volume as I pan across the middle."* (linear law) or
> *"It gets louder in the middle of the pan sweep."* (constant power measured
> in mono, or a constant-power law applied to a bus that already has an image)

A linear law holds `gL + gR` constant, so `gL^2 + gR^2` dips **3.01 dB** at
centre. Measured here before the fix: **-9.1 dBFS centred against -3.7 dBFS
hard left** on a bare CSAW voice. The same law is *correct* in mono, which is
why the symptom reverses depending on where it is heard.

The subtler version is applying the voice's constant-power law to a **mix bus**
(1.5). The bus then loses 3 dB for sitting in the middle, and because it
already carries an image, the law also squashes it.

**Test:** A9 catches the law. A10's mono-sum column catches the direction. A12
catches the bus/voice confusion, which neither of the other two can see because
both laws are internally consistent.

### 4.4 The low end lives in S and vanishes in mono

> *"When I turn the width up it sounds huge, but the bass disappears."*
> (reported from a mono or near-mono listening position)

A special case of 4.1 with its own entry because it is the commonest one and
the most damaging. Low frequencies are where a drone instrument puts its
weight, and low frequencies are where the ear localises worst — so a player
gets almost no stereo reward for widening the bass and loses all of it in mono.
Two detuned low voices panned hard apart are near-anti-phase at the beat
frequency; `M` at that moment is small and `S` is large.

**Test:** A7, flagging any harmonic below 300 Hz whose `S/M` exceeds +6 dB. The
width block itself passes A1–A6 while this is happening; the fault is in the
patch and the specification's job is to make it visible.

### 4.5 Truncation in the M/S round trip — a DC offset in one channel

> *"There's a tiny bit of hiss or crackle that's only in the left channel."*
> or, far more often, nothing at all — until two of them are stacked.

1.3. At unity width the obvious two-shift form puts the left channel 1 LSB low
on 50 % of samples and leaves the right exact: a **-96.3 dBFS DC offset on L
only**, and a half-LSB L/R asymmetry. Alone it is inaudible. Through a drive
stage, through a resonant filter at high Q, or through two width blocks in
series it is not, and because it is a *static* offset rather than noise, it
does not decay and it does not average out across voices.

It is also exactly the kind of fault a 1 LSB tolerance is designed not to find,
which is why A1 has no tolerance.

**Test:** A1, as an exact equality and a count of differing samples, plus the
per-channel mean error — the mean is what separates "rounding" from "bias".

### 4.6 One channel clips before the other

> *"When I play hard, the whole image lurches to one side."* or
> *"One side distorts first."*

A Haas line narrower than the bus it sits in. This bus deliberately carries
`FM1_FX_CEIL = 8.0`; a delay line that stores Q15 and limits on the way in
caps the delayed channel at 1.0 while the undelayed one passes 8.0 untouched —
up to **18 dB** of asymmetry on a hot bus, applied to one channel only, and
with distortion products on that channel only. The image moves with level,
which is the part that makes it sound broken rather than loud.

This is verbatim the lesson `fm1_rack.h` already records twice for the comb and
the filter — *it saturated INSIDE the loop, before any output gain, so it never
showed as clipping in a rendered file* — arriving a third time in the stereo
path.

**Test:** A15, and it **must** be run at 4.0 FS. At 0.95 FS the fault does not
exist and the test passes.

### 4.7 The widener drops out when the knob moves

> *"Sweeping the width knob makes one side cut out for a moment."*

A delay line that is **cleared** on a parameter change trades a click for a
silence. Clearing is the right instinct — playing out the other channel's
stale audio is a click *and* a moment of the wrong signal in the wrong ear —
but the cure costs the full line length, which here is up to **29 ms** of one
channel, every time the knob crosses the centre detent. The player sweeping the
control hears a hole, not a widening.

The same block has the opposite problem away from centre: changing the delay
*length* without changing side does **not** clear, so the read pointer jumps and
the player gets the click instead.

**Test:** A17, stepping one click at a time across the whole knob including the
detent, measuring the longest run below the floor.

### 4.8 A one-directional widener stacks voices instead of opening them

> *"I turned the widener up on both voices and they ended up in the same
> place."*

A widener that always delays the *same* channel pushes every source it touches
toward the same side. Two voices with it on land on top of each other rather
than opening apart — which is the entire reason to have the control. The cure
is a **bipolar** control: centre is no delay, and either channel can be the
early one. The HAAS control here is already bipolar and this entry exists so
that it stays that way, and so the same mistake is not made when the widening
becomes per-voice.

**Test:** A13, which asserts the **sign** of the measured lag and not only its
magnitude. A magnitude-only test passes a one-directional widener.

---

## 5. Current implementation: known gaps

Assessed 2026-10-27 against `dsp/engine/fm1_rack.h`, `dsp/engine/fm1_drone.cc`
and `dsp/shared/fm1_pan_table.h` at 44.1 kHz. **These are recorded, not
fixed.**

What already holds, and is worth stating because most of this block is right:
the pan law **is** constant power and the generated table holds
`gL^2 + gR^2` to **±0.0013 dB** across the whole knob (A9 passes with 40× of
margin); the ends are exact — unity into the near channel, zero into the far
one (P4/A10 pass); MONO reads the table at centre rather than branching, so a
mono voice matches a centred one (P6 passes); the mix buses correctly use a
**balance** and not the voice's pan law, with the reasoning written down at the
call site (P7 passes); `FX_WIDTH`'s mono sum **is** bit-exactly invariant across
the whole width knob, because `(wl + wr)/2 = m` whatever `p1` is, so the
central mono-compatibility guarantee W4 holds today (A4 passes); width 0 is an
exact collapse (W3/A3 passes) and a centred source stays centred at every width
(W2/A2 passes); and HAAS is bipolar about a centre detent, so 4.8 is already
avoided by construction.

| # | Gap | Measured | Claim |
| --- | --- | --- | --- |
| 1 | **`FX_WIDTH` at unity is not an identity.** Both call sites use `m = (il+ir)>>1; sd = (il-ir)>>1`. The two floors do not cancel: `il+ir` and `il-ir` always share parity, so on every odd-sum sample the left channel comes out `il-1` and the right comes out exactly `ir`. The existing test asserts `within 1 LSB`, which is precisely the band this error occupies — so the test passes and has always passed. | over 200,000 random stereo samples at `p1=64`: **50.0 % of samples differ**; L error histogram is `{-1: 100086, 0: 99914}`, R error is `{0: 200000}`; mean L error **-0.5004 LSB = -96.3 dBFS DC**, mean R error 0.0000. `(1,0) -> (0,0)`; `(2,1) -> (1,1)`; `(0,1) -> (-1,1)` | **W1 / A1** |
| 2 | **HAAS runs before the mix buses are summed into the bus.** The HAAS block sits at `fm1_drone.cc:2129`; the mix-bus accumulation that does `bus_[2*i] += l` is at `:2172`, after it. So **anything routed through a MIX bus is never widened** — the control silently does nothing for those voices, and whether HAAS works at all depends on which cable the player chose. The comment block above HAAS ("master, then the one saturation point") belongs to the master stage 90 lines further down and has drifted. | structural; not measured | **H1 / A13** (the control must act on the signal the panel implies) |
| 3 | **The HAAS line is int16 and soft-clips on the way in.** `haas_[w] = (int16_t)fm1_soft_clip(bus_[i*2+ch])`. `fm1_soft_clip` knees at 0.5 and hard-limits at 1.0 (`Q15_ONE`), while the bus is explicitly built to carry `FM1_FX_CEIL = 8.0`. The **delayed** channel is therefore limited at 1.0 and the **undelayed** one passes up to 8.0 into the master stage — and the delayed channel is then soft-clipped a *second* time at the output. One channel limited twice at a threshold the other never meets. This also breaks the all-pass claim that is the entire justification for the technique. | up to **18 dB** of L/R asymmetry at the bus ceiling, with distortion on one channel only; invisible below 0.95 FS | **H2 / A14**, **H3 / A15** |
| 4 | **Crossing the centre detent zeroes the whole line.** `if (side != haas_side_)` clears all 1536 entries, including when the side becomes 0. Sweeping HAAS through centre therefore drops up to **1280 samples = 29.0 ms** of one channel. Away from centre the opposite holds: changing `hd` without changing side does **not** clear and does not crossfade, so the read pointer jumps and the output clicks. | 1280 samples at the extremes, 29.03 ms | **H5 / A17** |
| 5 | **The HAAS taper puts all its resolution in the wrong place.** The map is linear in time: 20 samples (0.454 ms) per click, 64 clicks a side. The perceptually interesting region — 0 to about 1 ms, where the image moves from centre to fully lateralised — is covered by **two clicks**. The remaining 62 clicks cover 1 to 29 ms, which is the region the source comment itself describes as "past where it stops reading as width and starts reading as a slap". There is no fine width control, and the first click is already a large jump. | click 1 = 0.454 ms, `f1` = 1102.5 Hz; click 2 = 0.907 ms; clicks 3–64 = 1.36…29.03 ms | — |
| 6 | **No mono-sum monitoring anywhere in the instrument.** The source comment at the HAAS block says *"The MIX page's MONO switch exists to let you hear that while the DAW is recording"*. There is no such switch. `P_MONO` is a **per-voice** control on the AMP page: collapsing the output needs it set on all four voices *and* HAAS returned to centre, and even then it does not collapse the FX rack's own stereo output or the mix buses. The one true mono button available is an `FX_WIDTH` channel at `p1 = 0` placed last in the chain — and that cannot catch the HAAS comb, because HAAS is downstream of the rack. For an instrument whose specification is organised around mono compatibility, there is no way to hear the mono sum. | structural | **H6 / A18**, and the whole of §4.2 |
| 7 | **The pan centre is half a step right of centre.** A 0..127 knob has no centre; at `pan = 64` the table gives `gL = fm1_pan_q12[63] = 2878` and `gR = fm1_pan_q12[64] = 2914`. Within claim P2's 0.25 dB bound and far below the ~1 dB ILD threshold, so this is a recorded floor rather than a failure — but it is a **bias**, identical in sign on every voice, so four centred voices are all offset the same way rather than averaging out. The `test_mix.cc` comment describes it as "one LSB of asymmetry", which understates it by a factor of 36. | **+0.108 dB** right; power sum **-0.0008 dB** | **P2 / A10** |
| 8 | **The HAAS knob cannot reach the documented range and the documented default is wrong.** `docs/MIDI_SPEC.md` lists CC 23 as *"0–127, default 0, stereo width via a 0–35 ms channel delay"*. The implementation is **bipolar about 64** (`K_BIP`, default 64), and the delay reaches **29.03 ms** at knob 0 and **28.57 ms** at knob 127 — the two ends are not even equal, because `hd = |h|*1280/64` with `h` running -64…+63. A host reading the MIDI spec will send 0 expecting "off" and get the maximum delay on the left channel. | documented 0–35 ms unipolar; actual ±29.03/28.57 ms bipolar; one side 20 samples shorter than the other | **H1 / A13**, **H6 / A18** |
| 9 | **`FX_WIDTH`'s top is 1.984×, not 2×, and MIX is a second width control.** `sd * p1 >> 6` with `p1` capped at 127 gives a maximum side gain of `127/64 = 1.984375`. Separately, the dry/wet blend makes the effective width `1 + (w-1)*mix/128`, so MIX moves width toward **1.0** (identity), not toward dry-as-bypass — two knobs on one axis, with the finer one unlabelled. Neither is wrong; both are undocumented, and the second is the only place in the instrument where MIX at 0 is a *more* exact identity than the effect's own unity setting (see gap 1). | side gain 0.000 … 1.984375 in 128 steps | — |
| 10 | **`FX_WIDTH` uses 2 of its 16 parameter slots.** MIX and WIDTH; P3…P16 are `"----"`. This is the same pattern `DELAY.md` and `CHORUS.md` record, and it is listed here only so the count is written down — unlike those two, width genuinely does not have fourteen more things to control. The slots that would earn their place are a **mono-maker frequency** (width applied only above a crossover, so the bass stays in M — the direct cure for 4.4) and a **side-channel high-pass**, which is the same idea by another route. | 2 of 16 | — |

**The three that change what a player hears, in order.**

Gap 3 is first because it is the only one that is *audibly wrong in stereo*:
one channel limited 18 dB below the other, on a bus explicitly built for the
headroom, falsifying the all-pass property that is the entire argument for
using a Haas delay at all. Gap 2 is second because it makes the HAAS control
non-deterministic from the player's point of view — it works or it does not,
depending on a routing choice made on a different page. Gap 6 is third and is
the one this document exists to raise: **the instrument cannot hear its own
mono sum.** Every mono-compatibility claim in section 2 is measurable on the
host and none of them is checkable on the device, so the comb in 4.2 reaches a
player through a venue PA rather than through a button.

Gap 1 is the cheapest to fix and the clearest lesson — the correct form in 1.3
is one shift fewer than the wrong one — but it is a -96 dBFS DC offset, and
honesty about the ordering matters more here than putting the identity failure
at the top because it is the most embarrassing.

## Licence

`dsp/` is MIT and stays GPL-free. The mid/side transform, the three pan laws
and the comb response of a summed delay are standard published results and are
stated here from first principles; the derivations above are complete enough to
implement from and cite nothing proprietary. Several GPL-3.0 firmwares in
`references/` — Dinghy, hortator, JIANT — contain stereo width and pan code;
none of it was read into this document or into `dsp/`, and nothing from them
may be (`docs/LICENSE_REGISTER.md`).
