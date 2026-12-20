# Reverb — reference specification

What the reverb is supposed to be, stated once, with numbers, so that the code
can be judged against something other than the last complaint.

This document is **normative**. It describes a known-good reference algorithm
and the measurements that decide whether an implementation is that algorithm.
It is not a description of `fx_rv1()`. Where the current code departs from
this, the departure is recorded in §5 and nowhere else — the rest of the
document stays clean so that it can be read as a target.

> **Licence.** The algorithm here is Jon Dattorro, *"Effect Design, Part 1:
> Reverberator and Other Filters"*, JAES 45(9), September 1997 — published
> literature. Its structure, its delay table and its coefficients are facts
> and may be stated and implemented freely. `dsp/` stays MIT. Nothing in this
> document came from, or may be derived from, the GPL-3.0 firmwares under
> `references/` (Dinghy, Felucca, hortator, JIANT); those may be read for
> ideas and named, never copied. See `docs/LICENSE_REGISTER.md`.

---

## 0. Why a plate, and why this one

Reverberation is not echo. An echo train is a handful of repeats you can
count; a reverb is a tail you cannot. The whole engineering problem is getting
from the first to the second cheaply, and there are two families of answer:

* **Feedback delay networks** — N delay lines stirred by an orthogonal matrix.
  Correct on paper, and it is what this project tried first. Four bare delay
  lines in a loop are four echo trains, and a Hadamard matrix mixes them
  without ever making any one of them denser. It measured right on every axis
  and sounded, verbatim, like "a broken chirpy resonator mess".
* **Griesinger's plate** — one long loop with **allpass filters inside it**.
  Each pass round the loop runs the signal through allpasses that smear it in
  time without colouring it, so echo count multiplies on every lap instead of
  staying put. This is the family that sounds like a room.

Dattorro's 1997 paper is the published, fully specified member of the second
family: Griesinger's topology with every delay length, every coefficient and
every output tap written down. It is the reference because it is *complete* —
you can implement it from the paper and compare numbers, which is the entire
point of having a reference.

---

## 1. The reference algorithm

### 1.1 The whole structure

```
          in (mono)
            │
            ▼
      ┌──────────┐    ┌───────────┐   ┌─────┐ ┌─────┐ ┌─────┐ ┌─────┐
      │ PRE-DELAY├───►│ BANDWIDTH ├──►│ AP  ├►│ AP  ├►│ AP  ├►│ AP  ├─┐
      │ 0..100ms │    │  1-pole LP│   │ 142 │ │ 107 │ │ 379 │ │ 277 │ │
      └──────────┘    └───────────┘   └─────┘ └─────┘ └─────┘ └─────┘ │
                                        g=.75   g=.75   g=.625  g=.625│
                                                                      │
                                               apout ─────────────────┤
            ┌─────────────────────────────────────────────────────────┘
            │                    THE TANK — a figure of eight
            │
            ▼          (+)◄──────────────────────── × decay ◄────────┐
     ┌──────────────┐   │                                            │
     │ MOD ALLPASS  │◄──┘                                            │
     │  672, g=-0.7 │   ← modulated, excursion ≤ 16 samples @ ~1 Hz  │
     └──────┬───────┘                                                │
            ▼                                                        │
     ┌──────────────┐  ┌──────────┐  ┌────────────┐  ┌────────────┐  │
     │ DELAY 4453   ├─►│ DAMPING  ├─►│ ALLPASS    ├─►│ DELAY 3720 ├──┤
     │              │  │ 1-pole LP│  │ 1800, g=.5 │  │            │  │
     └──────────────┘  └──────────┘  └────────────┘  └────────────┘  │
                                                                     │ × decay
            ┌────────────────────────────────────────────────────────┘
            ▼          (+)◄──── apout (the SAME input feeds both halves)
     ┌──────────────┐
     │ MOD ALLPASS  │
     │  908, g=-0.7 │
     └──────┬───────┘
            ▼
     ┌──────────────┐  ┌──────────┐  ┌────────────┐  ┌────────────┐
     │ DELAY 4217   ├─►│ DAMPING  ├─►│ ALLPASS    ├─►│ DELAY 3163 ├──┐
     │              │  │ 1-pole LP│  │ 2656, g=.5 │  │            │  │
     └──────────────┘  └──────────┘  └────────────┘  └────────────┘  │
                                                                     │ × decay
            └────────────────────────────────────────────────────────┘
                    (back to the first half's summing node)

   L and R are built from SEVEN TAPS EACH, read out of the middle of
   those lines — see §1.7. They are not the ends of the halves.
```

The figure of eight is the thing to understand. It is **one loop**, not two.
`apout` is injected into both halves at once; each half's output feeds the
*other* half's input through the decay gain. A signal therefore returns to
where it started after traversing **both** halves, and the round-trip gain is
`decay²`, not `decay`. Everything in §2.3 and §3.T4 depends on that.

### 1.2 Input conditioning

**Pre-delay** is a plain delay line, 0 to 100 ms, ahead of everything. It is
not decoration: a room with no pre-delay has its walls inside the listener's
head. The dry transient arrives, then the room answers. 20–40 ms reads as a
large hall; 0 reads as a plate.

**Bandwidth** is a one-pole lowpass on the input only:

```
    y[n] = bw·x[n] + (1 - bw)·y[n-1]          bw = 0.9995 (default)
```

`bw = 1` is a wire. Its job is to keep high-frequency input out of the tank in
the first place, where the damping filter would only have to take it out again
on every lap — and where, in a fixed-point implementation, it would be
re-quantised on every lap while it did so. Cheap, and it goes in front.

### 1.3 Input diffusion — four allpasses

Each stage is the standard single-multiply allpass on a delay of length `L`:

```
    v    = x + g·line[tail]
    line[head] = v
    y    = line[tail] - g·v          H(z) = (z⁻ᴸ - g)/(1 - g·z⁻ᴸ)
```

`|H| = 1` at every frequency. It spreads energy in time and does nothing to
the magnitude spectrum, which is exactly the property wanted: a click becomes
a cloud with no change in tone.

Four of them in series, lengths 142, 107, 379, 277, coefficients 0.75, 0.75,
0.625, 0.625. The first pair is short and strong — it breaks the transient.
The second pair is three times longer and weaker — it spreads the pieces.
Running all four at the same length or the same coefficient does not work:
identical stages reinforce into one longer allpass with audible pre-ring.

### 1.4 The tank

Each half is: **modulated allpass → long delay → damping lowpass → allpass →
long delay → ×decay → the other half**.

The two halves are not symmetric and must not be. Their lengths differ
(672/4453/1800/3720 against 908/4217/2656/3163) so that the two output
streams decorrelate, which is what produces a stereo image from a mono input.
Making them equal gives a reverb that is loud and mono.

### 1.5 Why the tank allpasses are modulated

A fixed allpass network is a resonator. Its poles sit at fixed frequencies set
by the delay lengths, and every one of them rings at that frequency for the
whole length of the tail. With a long decay those modes stop being a tail and
become a *tuned pipe* — the sound players describe as metallic, or as "the
reverb has a note in it".

Moving a read point inside the loop by a few samples, slowly, moves those
poles. A mode that is being swept cannot build up at any one frequency. Sixteen
samples of excursion at about 1 Hz is enough — that is roughly ±0.5 ms on a
150 ms delay, a pitch deviation of a few cents, far too small to hear as
vibrato and more than enough to stop a pole accumulating.

Two rules:

* **The modulation must be inside the loop.** A modulated *input* diffuser
  changes what goes in; it does not move the tank's own poles, which are what
  ring. Modulating the input stage is not a substitute and does not fix
  metallic tails.
* **The modulated read must be interpolated.** Stepping the tap by whole
  samples at 1 Hz is a click per step, buried but present as a tick in the
  tail. Linear interpolation is sufficient here.

### 1.6 Damping and decay

**Damping** is a one-pole lowpass *inside* the loop, one per half:

```
    y[n] = (1 - d)·x[n] + d·y[n-1]            d = damping, 0.0005 default
```

Because it is inside the loop, the player hears its **per-lap** attenuation,
not its one-shot response: a gentle filter applied twenty times is a steep
one. This is what makes high frequencies die before low ones, which is what
every real room does and the single most important cue that the tail is a
space rather than an effect.

**Decay** is one scalar on each half's output, 0 to 1, 0.5 default. Round-trip
gain is `decay²` (§1.1), so the relationship to reverberation time is

```
    RT60 = -3·T_rt / log10(decay²)         T_rt = round-trip time, seconds
    decay = 10^( -3·T_rt / (2·RT60) )
```

At Dattorro's rate the tank round trip is 21,589 samples = **725 ms**, so:

| RT60 | decay |
| --- | --- |
| 1.0 s | 0.082 |
| 2.0 s | 0.286 |
| 4.0 s | 0.534 |
| 8.0 s | 0.731 |
| 16.0 s | 0.855 |

Two things fall out of that table and both matter.

* **The shortest achievable RT60 is about the round-trip time.** You cannot
  build a 300 ms room out of a 725 ms loop; you get one lap and then silence,
  which is a slapback. Short rooms need short lines, not a lower decay.
* **The knob must be calibrated in RT60, not in `decay`.** `decay` is
  massively non-linear in time — the top 15% of its travel covers half the
  useful range. Any control that hands `decay` straight to the user is a
  control where nothing happens until the end.

### 1.7 The output taps

This is the part implementations skip, and skipping it is audible.

L and R are **each a sum of seven taps**, read from fixed positions *inside*
the tank's delay lines — not from the ends of the halves. Each tap is scaled
by 0.6, and the signs alternate. Four taps come from the opposite half and
three from the near half.

```
 node A1 = left  tank, the 4453 delay        node B1 = right tank, the 4217 delay
 node A2 = left  tank, the 1800 allpass      node B2 = right tank, the 2656 allpass
 node A3 = left  tank, the 3720 delay        node B3 = right tank, the 3163 delay

 yL = 0.6·B1[266] + 0.6·B1[2974] - 0.6·B2[1913] + 0.6·B3[1996]
    - 0.6·A1[1990] - 0.6·A2[187]  - 0.6·A3[1066]

 yR = 0.6·A1[353] + 0.6·A1[3627] - 0.6·A2[1228] + 0.6·A3[2673]
    - 0.6·B1[2111] - 0.6·B2[335]  - 0.6·B3[121]
```

`X[k]` means "the sample `k` positions into line `X`", i.e. written `k`
samples ago.

Why it is not optional:

* **Density.** Seven taps per output multiply the echo count at the output by
  seven for the cost of seven adds. Reading one node gives you the density
  that node happens to have; reading seven gives you their union.
* **Early reflections.** The short taps (266, 187, 121, 353, 335) arrive
  within a few milliseconds and are what a listener hears as room *size*. A
  reverb with no short taps has no early reflections at all, however much you
  tell yourself its level is "carried by early reflections".
* **Stereo.** The cross-wiring — L fed mostly from the right half, R mostly
  from the left — with opposing signs is what decorrelates the two outputs.
  Taking L and R from the two halves' ends gives a correlated pair with a
  noticeable common-mode component, which collapses in mono.

### 1.8 The table

**All lengths are in samples at fs = 29,761 Hz**, which is the rate Dattorro
specifies. It is not a typo and not a studio rate; it is simply the rate the
paper's numbers are given at, and every length must be rescaled before use.

| Block | Length (smp) | ms | Coefficient |
| --- | ---: | ---: | --- |
| Pre-delay | 0 … 2,976 | 0 … 100 | — |
| Input bandwidth LP | — | — | `bw` = 0.9995 |
| Input diffuser 1 | 142 | 4.77 | +0.750 |
| Input diffuser 2 | 107 | 3.60 | +0.750 |
| Input diffuser 3 | 379 | 12.73 | +0.625 |
| Input diffuser 4 | 277 | 9.31 | +0.625 |
| Tank A: mod allpass | 672 | 22.58 | −0.700 |
| Tank A: delay | 4,453 | 149.63 | — |
| Tank A: damping LP | — | — | `d` = 0.0005 |
| Tank A: allpass | 1,800 | 60.48 | +0.500 |
| Tank A: delay | 3,720 | 124.99 | — |
| Tank B: mod allpass | 908 | 30.51 | −0.700 |
| Tank B: delay | 4,217 | 141.70 | — |
| Tank B: damping LP | — | — | `d` = 0.0005 |
| Tank B: allpass | 2,656 | 89.24 | +0.500 |
| Tank B: delay | 3,163 | 106.28 | — |
| Decay | — | — | 0.500 |
| Excursion | ≤ 16 | ≤ 0.54 | ~1 Hz |
| Output tap gain | — | — | 0.600 |

Dattorro ties the second tank allpass to the decay:
`decay_diffusion_2 = clip(decay + 0.15, 0.25, 0.50)`. A long decay wants more
diffusion in the loop because the signal gets more laps in which to ring; a
short one wants less, because at short decays the diffusion itself becomes the
sound.

#### Rescaling to another sample rate

Delay lengths are **times**, so they scale:

```
    L' = round( L · fs_new / 29761 )
```

then **move L' to the nearest prime** and **re-verify pairwise coprimality**
(§2.1). Do not divide an existing scaled table to get a second one — halving
2,113 gives 1,056.5, and rounding that gives a composite. Choose each length
afresh.

Excursion scales the same way. The output tap positions scale the same way and
must stay strictly inside their (new) line lengths.

Filter coefficients **do not scale** — they must be re-derived, because a
one-pole coefficient is a corner frequency only relative to the rate it runs
at. For a pole `a` (so `y[n] = (1-a)x[n] + a·y[n-1]`, corner
`fc = -fs·ln(a)/2π`), holding `fc` constant across a rate change is

```
    a' = a ^ (fs_old / fs_new)
```

Halving the rate therefore **squares** the pole. Carrying a damping
coefficient unchanged from 44.1 kHz to 22.05 kHz moves its corner down an
octave — the tail gets darker than designed, and the loop loses more per lap
than the decay coefficient says it should.

---

## 2. Expected behaviour

Five claims. Each is testable and each has a test in §3.

### 2.1 The tank delay lengths must be mutually prime

**Claim.** The greatest common divisor of every pair of delay lengths in the
tank (and ideally in the diffusers too) is 1.

**Why.** A delay line of length `L` has resonant modes at every multiple of
`fs/L`. Two lines of lengths `L₁` and `L₂` share a mode wherever
`k₁·fs/L₁ = k₂·fs/L₂` — that is, at every multiple of `fs/gcd(L₁,L₂)`... in
the sense that their mode combs line up once per `lcm` and the shared modes
are reinforced on every lap. If `gcd(L₁,L₂) = g > 1`, there are `g`-fold
coincidences spread right across the spectrum, and those coincident modes get
two lines' worth of gain while everything around them gets one.

**What goes wrong.** The coincident modes ring longer than the rest of the
tail. A few of them, at related frequencies, is a pitch. The tail acquires a
note; players describe it as metallic, as boingy, or as "there's a tuned
resonance in there". It is worst on percussive input and on long decays —
exactly where a reverb is supposed to sound best.

Worst case is lengths with a common factor of 2 or a small integer ratio. Two
lines at 4,000 and 2,000 are not two lines; they are one line with the modes
at every even multiple doubled.

Primes are the easy way to guarantee `gcd = 1`, which is why everyone uses
them, but the requirement is coprimality, not primality.

### 2.2 DC accumulates in the loop unless something stops it

**Claim.** Every element in the tank has **unity gain at DC**, so a DC offset
entering the loop is multiplied by the decay gain and added to itself for
ever.

**Why, element by element.**

* The damping lowpass, `y[n] = (1-d)x[n] + d·y[n-1]`, has DC gain
  `(1-d)/(1-d) = 1`. It is a lowpass. DC is the one frequency it will never
  remove.
* The allpasses, `(z⁻ᴸ - g)/(1 - g·z⁻ᴸ)`, have gain `(1-g)/(1-g) = 1` at
  `z = 1`. Unity at every frequency, DC included.
* The delays are unity at every frequency by definition.

So the tank's DC gain per lap is exactly the decay gain, and a constant input
offset `x` settles at

```
    x · (1 + k + k² + k³ + …) = x / (1 - k)
```

At `k = 0.98` that is **50×**. A DC offset of 1% of full scale becomes half of
full scale. At `k = 0.95` it is 20×; at `k = 0.9`, 10×.

Where the offset comes from: an oscillator that is not DC-free (a saw and a
pulse both have DC unless they are explicitly corrected), a one-sided
waveshaper, an asymmetric saturator, an envelope that opens on a non-zero
sample — and, in fixed point, **any rounding mode that is not symmetric about
zero.** `>> 2` floors toward minus infinity, which is a half-LSB of DC on
every multiply; inside a loop with a gain of 0.98 that half LSB is 25 LSBs.

**Where the DC blocker goes.** One per half, **inside the loop, immediately
after the damping lowpass and before the tank allpasses.** First-order, corner
5–20 Hz:

```
    y[n] = x[n] - x[n-1] + R·y[n-1]          R = 1 - 2π·fc/fs
```

* **Inside** the loop, not on the input. An input-side blocker stops offsets
  that *arrive*; it does nothing about offsets *generated* inside by rounding,
  by saturation, or by a pitch shifter, and those are the ones that survive
  for ever.
* **After the damping filter**, because the damping filter's state is itself
  an integrator of whatever DC is present and should be fed clean.
* **Not at the output.** An output blocker hides the symptom and leaves the
  loop's headroom being eaten.

**What the player hears without one.** A low rumble that *builds* while they
hold a drone and does not decay when they release it — the tail ends but the
rumble is still there. Then, as the offset grows, the tail starts compressing
and dulling, because the DC is consuming the loop's headroom and every
saturator in the path is working on a signal that is no longer centred. On a
long-decay patch it can take ten or twenty seconds to become obvious, which is
why it gets reported as "it goes weird after a while" rather than as a DC
fault.

### 2.3 Level independence: wet level must not follow the decay knob

**Claim.** At 100% wet, with a steady input, the output level must be within
**±1.0 dB** across the whole DECAY range, and within **±1.5 dB** of the dry
level.

**Why a fixed input gain cannot do it.** The wet signal's level is not the
input gain. It is the input gain times the sum of every lap the loop has
taken, because the makeup *is* the recirculation. For a loop with round-trip
amplitude gain `G`, the laps are mutually uncorrelated (that is what the
diffusers are for), so they sum in power:

```
    settled amplitude  ∝  sqrt( 1 + G² + G⁴ + … )  =  1 / sqrt(1 - G²)
```

That runs from 1.0 at `G = 0` to 5.0 at `G = 0.98` — **14 dB of level change
on a control that is supposed to change how *long* the tail is.** A loop that
recirculates less arrives quieter. This is not a tuning problem that a better
fixed gain can solve; the gain that is right at one decay setting is wrong at
every other.

**The correct compensation** is to pre-scale the input by the reciprocal:

```
    input_gain = g_base · sqrt(1 - G²)        G = decay²  (figure of eight!)
               = g_base · sqrt(1 - decay⁴)
```

normalised so that it equals `g_base` at whatever decay setting the base gain
was measured at. Three notes:

* **`G` is the round-trip gain.** In the figure of eight a signal passes
  through the decay scalar twice per lap, so `G = decay²` and the compensation
  is `sqrt(1 - decay⁴)`, not `sqrt(1 - decay²)`. Getting this wrong
  over-corrects at the top of the knob: at `decay = 0.98`, `sqrt(1-decay²)` is
  0.199 against the correct 0.279 — **2.9 dB too much attenuation** exactly
  where the tail is longest.
* **It is a table, not a square root.** The compensation changes only when the
  knob moves. One lookup and one multiply at knob rate; nothing per sample.
* **It also buys headroom where headroom is short.** Long decays are where
  the loop accumulates most and where it clips. Feeding them less input is
  the same fix twice.

**The remaining error is measured, not modelled.** The `1/sqrt(1-G²)` law
assumes the laps are uncorrelated and that nothing else in the loop is
level-dependent. Damping, saturation and the output taps all break that
slightly. The acceptance criterion is the measurement in §3.T5, not agreement
with the formula — but a room that needs a *large* empirical correction on top
of the formula is telling you the model is being applied wrongly, not that the
room is unusual.

### 2.4 The dry path must be bit-identical

**Claim.** At 0% wet, `out[n] == in[n]` for every sample, exactly, on both
channels. Not "within a dB". Not "below the noise floor". **Equal.**

This is an absolute requirement, and it is the cheapest one in the document to
satisfy and the easiest to break. The reason it is absolute: a reverb is a
parallel effect, and the dry path is the signal. If the dry path is not an
identity, every patch that uses the reverb has a filtered, delayed, or
quantised version of the instrument in it, and no amount of adjusting the
reverb will get it back. Worse, the fault is *silent* — it sounds like the
synth, just slightly wrong, and it gets chased in the oscillator.

The mix law must therefore be one that is exact at the ends:

```
    out = dry + ((wet - dry) · mix) >> shift          mix = 0  ⇒  out = dry
```

and **not**

```
    out = (dry·(FULL - mix) + wet·mix) >> shift
```

which at `mix = 0` gives `(dry · FULL) >> shift` — off by a scale factor of
`FULL/2^shift` and a truncation. With `FULL = 127` and `shift = 7` that is
0.992, a loss of 0.07 dB plus a quantisation, on every sample, for ever.

**Why a half-rate implementation is especially at risk.** A reverb that runs
its network at `fs/2` needs a decimator on the way in and an interpolator on
the way out. Both are filters. If they are applied to the *signal* rather than
to the *wet branch only*, the dry path acquires:

* the decimation filter's lowpass — a `[1,2,1]/4` kernel is −3 dB at about
  `fs/6`, so the top octave of the instrument is gone at 0% wet;
* the interpolator's half-sample delay — inaudible alone, but it comb-filters
  against any parallel path, including a second FX channel carrying the same
  voice;
* the network's sample-pair phase — the output only updates every second
  sample, so the dry gets a zero-order-hold staircase if the interpolation is
  skipped.

The structural rule: **the half-rate boundary belongs strictly inside the wet
branch.** Decimate the wet input, run the network, interpolate the wet output,
then mix. The dry sample that goes into the mix must be the one that came in,
untouched, taken before any of this.

### 2.5 Echo density and modal density

A reverb has two densities and they fail differently.

**Echo density** is how many discrete reflections arrive per second. It is
what "chirpy" hears. Measure it as **crest factor** — peak divided by RMS —
over short windows of the impulse response:

| Tail | Crest factor (per 10 ms window) |
| --- | --- |
| Gaussian noise (the target) | ≈ 3.5 (11 dB) |
| Dense, musically acceptable | ≤ 4.5 (13 dB) |
| Thin | 5 – 8 |
| Discrete echoes — a failure | 10 – 25 |

A dense tail *is* noise, statistically. If any 10 ms window after the onset
scores above 4.5, there are individual reflections standing out of it, and
they will be heard as grains or chirps.

**Modal density** is how many resonant modes per Hz. It is what "metallic"
hears, and crest factor does not see it — a tail can be perfectly dense in
time and still ring at six frequencies. Measure it as **zero-crossing rate**:

| Tail | Zero crossings/s at fs = 44.1 kHz |
| --- | --- |
| Dense, band-limited to ~8 kHz | 4,000 – 9,000 |
| A few modes ringing | 200 – 2,000, and *stable* over time |

The diagnostic is stability, not the absolute number. A dense tail's ZCR
drifts as the damping takes the top off. A modal tail's ZCR locks to a number
and stays there, because it is the pitch of the mode that survived.

**How fast it must become dense.** Griesinger's working figure is 1,000
echoes/s for a tail to stop being countable and 10,000/s to be indistinguishable
from noise. For this structure:

* **within 30 ms** of the onset the crest factor should be below 6;
* **within 80 ms** it should be below 4.5 and stay there for the whole tail;
* a reverb that is still above 6 at 150 ms is not dense and no amount of decay
  will fix it — it needs more or better diffusion, not more loop gain.

---

## 3. The acceptance test

### 3.0 Why a sawtooth

An ideal sawtooth of fundamental `f₀` has harmonic `n` at amplitude exactly
`1/n` and phase exactly known. Nothing else is in it. That makes a saw a
**comb of calibrated test tones**: one buffer measures the frequency response
at every harmonic at once, against a reference that is known analytically
rather than measured.

Concretely, for a saw the test does not even need the `1/n` — it measures
`|OUT(n·f₀)| / |IN(n·f₀)|` per harmonic, and the `1/n` cancels. What the saw
buys is that **every bin that matters has signal in it**, at a level that is
known in advance, so a missing or added harmonic is unambiguous.

Impulses are used for the time-domain tests, where a saw tells you nothing.

#### Signal generation — get this right or every test lies

* **Bin-align the fundamental.** Pick `N` (the FFT length) and set
  `f₀ = fs · M / N` for integer `M`. At `fs = 44,100` and `N = 65,536`, the
  bin is 0.6729 Hz; `M = 160` gives `f₀ = 107.666 Hz`. Every harmonic then
  lands exactly on a bin, the frame is periodic, and **no window is needed** —
  a rectangular window on a bin-aligned periodic signal has zero leakage. If
  you window a bin-aligned signal you smear the harmonics into their
  neighbours and the sub-fundamental test (T2) becomes meaningless.
* **Band-limit the saw.** A naive ramp aliases, and alias products land below
  the fundamental, which is precisely what T2 is looking for. Build it
  additively: sum `n = 1 … floor(fs/(2·f₀))` of `sin(2π·n·f₀·t)/n`. Slower,
  exact, and it is a test signal, not a voice.
* **Level.** −12 dBFS peak for the response tests. Low enough that no
  saturator in the path is near its limit, high enough to be far above the
  fixed-point floor.
* **Settle before measuring.** Run `max(4 × RT60, 2 s)` of signal before the
  measurement frame, and discard it. The tank has to fill.

---

### T1 — Dry-path identity

**Setup.** Reverb channel, MIX = 0 (0% wet), all other parameters arbitrary —
run it at several decay and damp settings, and run it with the reverb's own
state already excited (feed 1 s of signal at MIX = 127 first, then set MIX = 0).

**Signal.** The bin-aligned saw, 2 s. Then repeat with white noise at
−6 dBFS, and with a full-scale square wave.

**Measure.**
1. `max over n of |out[n] - in[n]|` on each channel.
2. The per-harmonic ratio `|OUT(n·f₀)| / |IN(n·f₀)|` in dB, for every harmonic
   up to Nyquist.

**Pass.**
* Sample difference **exactly 0**. Not small — zero. This is an integer
  comparison on an integer path and there is no tolerance to spend.
* Every harmonic at **0.0 dB**, which follows from the above and is reported
  because it is the number that localises the fault: a uniform negative
  offset across all harmonics is a mix-law scale error; a tilt that worsens
  with frequency is a decimation filter leaking into the dry path; a comb is
  the interpolator's delay beating against the dry.

**This test must be in the automated suite and must be the first one that
runs.** Everything else is a judgement call. This one is not.

---

### T2 — Wet spectrum, and nothing below the fundamental

**Setup.** MIX = 127 (100% wet). Run at three decay settings (short, mid,
long) × two damp settings (0 and mid) × every room.

**Signal.** The same bin-aligned saw. Let it settle (§3.0), then capture `N`
samples.

**Measure.**
1. Per-harmonic response `R(n) = 20·log10(|OUT(n·f₀)| / |IN(n·f₀)|)`.
2. Fit a smooth trend to `R(n)` versus `log(n)` — a 3rd-order polynomial is
   ample — and take the residuals.
3. **Sub-fundamental energy:** the total power in all bins with
   `0 ≤ f < 0.9·f₀`, relative to the power in the fundamental bin, in dB.
   Report the DC bin separately.
4. Repeat (3) on a capture taken in the **tenth** second of the same steady
   input.

**Pass.**
* **Sub-fundamental total ≤ −60 dB** relative to the fundamental.
* **DC bin ≤ −70 dB** relative to the fundamental.
* The tenth-second figure is **no higher than** the first — within 1 dB.
  Growth here is DC or LF accumulation (§2.2) and is a hard fail whatever the
  absolute number is.
* Residuals from the smooth trend: **σ ≤ 1.5 dB, max |residual| ≤ 4 dB.**
* The trend itself must be monotonically non-increasing with frequency above
  about 500 Hz. A reverb that is brighter than its input is a reverb with a
  resonance in it.

**Why "nothing below the fundamental" is the sharp test.** A reverb is a
linear system. Delays, allpasses, one-pole filters and a gain are all linear;
a linear system cannot produce a frequency its input does not contain. Energy
below `f₀` therefore cannot be reverb — it is one of exactly four things, and
each has a different fix:

| Sub-fundamental energy | Cause |
| --- | --- |
| At DC, growing with time | No DC blocker in the loop (§2.2) |
| At DC, constant | Asymmetric rounding or a biased saturator |
| Broadband, below `f₀`, constant | Aliasing in a half-rate path folding HF down |
| Narrow sidebands close to harmonics | Modulation — expected, and fine |

The modulation caveat: the modulated allpasses make the system mildly
time-varying, so each harmonic grows skirts of a few Hz. At `f₀ ≈ 108 Hz` a
±2 Hz skirt is nowhere near `0.9·f₀`, so the test is not affected. If you test
with a very low `f₀`, raise the sub-fundamental band's upper edge accordingly.

---

### T3 — Density, from an impulse

**Setup.** MIX = 127, decay long (so the tail is long enough to window),
damp 0. Every room.

**Signal.** A single full-scale impulse, then silence for 4 s.

A note that cost real time: an impulse is the right excitation for **density**
and the wrong one for **decay time**, and the difference bites the moment a
network runs at half rate. A 2:1 decimator averages each input pair, so a
one-sample impulse arrives at the network with half its energy by
construction, and tails appear to shorten by a second with nothing having
changed. Use an impulse for T3 and a burst for T4.

**Measure,** per non-overlapping 10 ms window of the left output, from the
first non-zero sample to the point the window RMS falls 40 dB below its peak:

* **crest** = `max|x| / rms(x)`
* **zcr** = (sign changes in the window) × 100, i.e. crossings per second

**Pass.**
* Crest **< 6.0** in every window from 30 ms onward.
* Crest **< 4.5** in every window from 80 ms onward.
* Crest never exceeds 6.0 again once it has gone below it. A late spike is a
  long line's echo arriving undiffused.
* ZCR from 80 ms onward: **≥ 3,000 crossings/s**, and its standard deviation
  across windows **≥ 5%** of its mean. A ZCR that is both low and *stable* is
  a mode, not a tail.
* Both channels pass, and the L/R correlation coefficient over the whole tail
  is **< 0.5** — a stereo reverb whose two sides correlate is a mono reverb
  with extra arithmetic.

---

### T4 — Decay time

**Setup.** MIX = 127, damp 0 (so the decay knob is the only thing setting the
time). Each room, at DECAY = 20, 40, 60, 80, 100, 127.

**Signal.** A **burst**: 500 ms of 220 Hz tone at −6 dBFS, then 20 s of
silence. A burst fills the network to the level it actually runs at before the
decay starts, which an impulse does not, and a drone release is a burst.

**Measure.** Schroeder backward integration of the post-burst tail:

```
    E(t) = ∫[t..∞] x(τ)² dτ,   in dB
```

Fit a straight line to `E(t)` between **−5 dB and −35 dB** relative to `E(0)`,
take its slope in dB/s, and report `RT60 = 60 / slope` (this is T30 doubled;
it is robust against the noise floor in a way that fitting to −60 dB is not).

**Pass.**
* Measured RT60 within **±15% or ±0.1 s, whichever is larger**, of the RT60
  the DECAY knob claims at that setting.
* **The knob must claim something.** A published table of knob position →
  RT60 in seconds, per room, is part of this specification's contract; derive
  the coefficient from it with the formula in §1.6, not the other way round.
  A DECAY control with no published time cannot fail this test, which is not
  the same as passing it.
* RT60 **monotonically increasing** with the knob, with no step larger than
  2× between adjacent test points. The useful range must be spread across the
  travel, not bunched at the top.
* The fit's correlation coefficient **r² ≥ 0.98**. A tail that does not decay
  as a straight line in dB is a tail with two decay rates in it — usually a
  mode outliving the diffuse field, or DC not decaying at all.

---

### T5 — Level independence

**Setup.** MIX = 127. Each room, at DECAY = 20, 40, 60, 80, 100, 127; repeat
at two DAMP settings.

**Signal.** The bin-aligned saw, settled per §3.0, 4 s of measurement.

**Measure.** RMS of the output over the measurement frame, in dBFS. Also
measure the RMS of the same input through MIX = 0 (which by T1 is the input
itself) as the dry reference.

**Pass.**
* **Peak-to-peak spread across the DECAY range ≤ 1.0 dB** for every room.
* **Every point within ±1.5 dB of the dry reference.**
* No room more than 1.5 dB from any other room at the same DECAY — switching
  rooms must change the character, not the level.

A failure here is diagnosable from the *shape*: a spread that rises with decay
means the compensation is missing or too weak; one that falls with decay means
it is too strong (check `G = decay²`, §2.3); one that is flat but offset is a
base-gain calibration error and is a one-constant fix.

---

### T6 — Linearity, and the clipping that hides as compression

**Setup.** MIX = 127, DECAY at maximum, DAMP 0 — the worst case for internal
level.

**Signal.** The bin-aligned saw at −26 dBFS, then the identical saw at
−6 dBFS. Settle fully for each.

**Measure.** Output RMS for each, in dB. The difference must be the input
difference.

**Pass.** `RMS(−6) − RMS(−26) = 20.0 ± 0.3 dB`.

Anything less means something in the loop is limiting. That is the only
practical way to see it: internal clipping in a reverb does not sound like
distortion, because the diffusers smear the clipped samples out into the tail.
It sounds like **compression** — the tail stops getting louder when you play
harder, and it dulls, and a player reports "the reverb squashes" or "it eats
the dynamics".

Run the same comparison at −46 dBFS as well: the difference against −26 dBFS
must also be 20.0 ± 0.5 dB. A shortfall at the *bottom* is the fixed-point
floor, not clipping, and wants more fractional bits in the loop rather than
less gain.

---

### T7 — Coprimality (static)

A unit test over the tables, not a signal test. For every pair of delay lengths
in each room's tank: `gcd(Lᵢ, Lⱼ) == 1`. Include the diffusers. Include the
modulated taps' nominal lengths. Fail the build if not.

Three lines of code, catches the entire class of fault in §2.1, and it is the
only test here that cannot give a soft answer.

---

### T8 — Alias rejection (half-rate implementations only)

**Setup.** MIX = 127, any room.

**Signal.** A 15 kHz sine at −6 dBFS, 2 s, at `fs = 44.1 kHz`.

**Measure.** The fraction of wet output energy below 8 kHz, in dB relative to
total wet energy.

**Pass.** **≤ −40 dB.** Any energy down there is fold-down: a 15 kHz tone
decimated to 22.05 kHz with an inadequate anti-alias filter reflects to
7.05 kHz, which is in the middle of the tail's most audible band and is not
masked by anything.

A two-tap mean (`[1,1]/2`) is not an adequate decimation filter — it is about
−4 dB at 15 kHz. A `[1,2,1]/4` kernel is about −10 dB. Reaching −40 dB needs a
real half-band filter, and the cost of one is the honest price of running at
half rate. Record the number achieved; do not record "the dry is untouched" as
though it answered the question, because the test is about the wet.

---

### Reporting

One line per test, per room, per setting, with the measured number and the
threshold. A test harness that prints PASS/FAIL without the number is useless
for the thing this document exists for — seeing a figure drift before it
crosses a threshold. The existing `dsp/host/verb_probe.cc` and
`make -C dsp verb` are the right place for all of this.

---

## 4. Known failure modes

Each of these has been heard, by someone, on some reverb. The symptom column
is what gets reported; the test column is what settles it.

| Symptom as reported | Cause | Test |
| --- | --- | --- |
| "There's a rumble that builds up and doesn't go away" | DC accumulation in the loop (§2.2) | T2 |
| "It sounds fine then goes weird / squashed after twenty seconds" | Same — DC eating headroom until the saturators engage | T2, then T6 |
| "The low end disappears when I turn the reverb off" | Dry path is not identity: the dry is going through the decimation filter (§2.4) | T1 |
| "There's a phasiness on the dry sound" | Dry path delayed by the half-rate interpolator and beating against a parallel path | T1 |
| "The reverb gets louder when I make it longer" | No decay compensation on the input gain (§2.3) | T5 |
| "I can't set the mix — it's either nothing or too much" | Same, seen from the other end: the gain is right at one decay setting only | T5 |
| "It's got a ring / a note / it sounds metallic" | Non-coprime delay lengths (§2.1), or modulation missing from the tank (§1.5) | T7, T3 (ZCR), T2 (residuals) |
| "Cymbals come out chirpy / grainy" | Insufficient echo density — too few diffusers, or none inside the loop | T3 (crest) |
| "The reverb squashes when I play hard" | Clipping inside the loop at long decay — the diffusers smear it so it reads as compression, not distortion | T6 |
| "It's bright in a nasty way on high notes" / "there's a whistle" | Aliasing from half-rate decimation with an inadequate filter | T8 |
| "The tail is wide but it vanishes in mono" | Output taken from the two halves' ends instead of the cross-wired multi-tap (§1.7) | T3 (correlation) |
| "The knob does nothing until the last bit" | `decay` exposed directly instead of a calibrated RT60 mapping (§1.6) | T4 (monotonicity) |

---

## 5. Current implementation: known gaps

Measured against §1–§3. `dsp/engine/fm1_rack.h`, the `fx_rv_*` functions and
the `FX_RV_*` / `FM1_RV_*` tables. **Recorded first, fixed where a test
demanded it.** Several of these are deliberate and defensible; what matters
is that they are written down and testable rather than implicit. Gaps 5 and
6 are now closed and say so in place, with the before-and-after measurement
kept — a gap that is closed by deleting what it said cannot be checked.

1. **No DC blocker anywhere.** There is none on the input, none in the loop,
   none on the output. The damping filter and all six tank allpasses are
   unity at DC (§2.2), so the loop's DC gain is its decay gain and any offset
   in the source accumulates by `1/(1-krt)` — 50× at the top of the DECAY
   knob. `fx_rv_mul` truncates toward zero, which is symmetric and correctly
   avoids *generating* DC (and the comment explaining why is right), but that
   only means the loop does not manufacture offsets; it does nothing about
   offsets that arrive. **This is the highest-value gap in the list.**

2. **No multi-tap output.** `*wl = acc >> (FX_RV_Q - 1)` takes the single node
   at the end of each half. Dattorro's fourteen taps (§1.7) are absent
   entirely. Consequences, all testable: lower output echo density than the
   tank actually has; higher L/R correlation than the topology could give; and
   **no early reflections at all** — which contradicts the explanation in the
   header comment that HALL's level is "carried by early reflections rather
   than by what the tank accumulates". With no short taps there is nothing for
   early reflections to be carried *by*, so whatever makes HALL behave
   differently from the other rooms under T5, it is not that.

3. **The tank is not modulated; an input diffuser is.** `RV_AP1` is the first
   of the four *input* diffusers (`enum { RV_AP1, RV_AP2, RV_AP3, RV_AP4,
   RV_D1A, … }`), and LFO1's smear is applied there. Per §1.5 that changes
   what enters the tank but does not move the tank's poles, which are what
   ring. LFO2's modulation of the `RV_DEL2` tap *is* inside the loop and is
   doing the real work — so the structure has one modulator where it needs
   two, and pays for two.

4. **No input bandwidth filter.** Dattorro's one-pole input lowpass (§1.2) has
   no counterpart. The `[1,2,1]/4` decimator in `fx_rv_half` partly covers for
   it, but it is fixed, it is not a control, and it is about −10 dB at 15 kHz
   where §1.2's filter would be set by ear.

5. **The level compensation needed the right law AND the right shape, and
   the second took longer to find. CLOSED.** The first half of this gap was
   that `FM1_RV_DCOMP` used `sqrt(1-krt²)` where the figure of eight passes
   the `krt` scalar twice per lap and so implies `sqrt(1-krt⁴)` (§2.3).
   `scripts/gen_rv_dcomp.py` now derives the table and that part is settled.

   The second half is new and is what this gap should have said. The gap
   also asked “whether the per-room `FM1_RV_DSTR` fractions are measuring
   room physics or are absorbing this modelling error”, and guessed at HALL
   needing *none* of the correction. Both answers are now measured and both
   are no.

   * **There is no per-room physics on the boost side.** With the correct
     law and the packer fixed, ROOM, PLATE and HALL want 4096, 4032 and 3904
     — the model as written, to within a scan step. HALL's old 1024 was
     never a fit: it was the most correction HALL's *headroom* could take,
     and once the input gain is cut at the input and given back at the
     output (`FM1_RV_RTRIM` against `FM1_RV_OTRIM`) the bound disappears.
   * **One fraction cannot fit the knob, and the residual is a BOW.** Back
     the compensation out of the measurement and ask what fraction of the
     model each setting actually wants:

     | DECAY | 20 | 40 | 60 | 80 | 100 | 127 |
     | --- | ---: | ---: | ---: | ---: | ---: | ---: |
     | wanted | 0.97 | 0.90 | 0.85 | 0.76 | — | 0.46 |

     The best single constant left ROOM 0.93 dB, PLATE 1.00 and HALL 1.10 of
     spread against T5's 1.0. **That residual is not headroom**, which was
     the old explanation: cutting HALL's input by 6, 9 and 12 dB returns
     1.10 dB every time.
   * **The reason is that `1/sqrt(1-G²)` is the SETTLED level and above
     DECAY 100 the tank never settles.** RT60 is 21.8 s at DECAY 100 and
     54.9 s at 127; no note is 55 seconds long and T5's own excitation is
     five. A correction taken from an asymptote the signal never reaches
     over-corrects by the amount the signal falls short. Below DECAY 100 the
     tail is seconds, the asymptote *is* reached, and the model is right.
   * **So the strength is split at the table's own normalisation point**,
     DECAY 100, where `FM1_RV_DCOMP` is exactly 4096 and the correction is
     zero — the two halves meet on the same value, so the gain stays
     continuous in the knob and only its slope changes. `FM1_RV_DSTR` is the
     boost side, `FM1_RV_DSTC` the cut side, and it costs one `uint16` a
     room, one compare in `fx_rv_regain`, and nothing per sample.

     | spread across DECAY | one strength | two strengths |
     | --- | ---: | ---: |
     | ROOM | 0.93 dB | 0.66 dB |
     | PLATE | 1.00 | 0.61 |
     | HALL | 1.10 | 0.62 |
     | SHIMMER | 0.80 | 0.80 (unchanged by choice) |

   SHIMMER takes the same number on both sides, so its input gain is
   bit-for-bit what it was: the pitch shifter sits in its loop tap and
   nothing is allowed to change what circulates there (gap 12, T15).

6. **DECAY now claims a time, and the 59 s arithmetic was never the problem
   — the absence of a measurement was.** This gap used to read "the
   arithmetic does not obviously agree with the probe … nobody currently
   knows which". T4 has now been run. `rt60()` and `rt60_cal()` in
   `dsp/host/verb_probe.cc` do Schroeder backward integration of a 500 ms
   220 Hz burst at −6 dBFS, fit T30 between −5 and −35 dB and double it;
   `fm1_rv_rt60_cs()` in `dsp/engine/fm1_route.h` is the published knob →
   RT60 table T4 demands, and the reverb's DECAY slot displays through it as
   `K_RVSEC`.

   **Measured RT60, seconds, DAMP 0**, after the quantiser fix below
   (`r²` ≥ 0.979 everywhere, against T4's 0.98 bar — the one point that
   misses is ROOM at DECAY 20, by 0.001, on the shortest tail in the table):

   | DECAY | 20 | 40 | 60 | 80 | 100 | 127 |
   | --- | ---: | ---: | ---: | ---: | ---: | ---: |
   | ROOM | 0.68 | 0.95 | 1.53 | 3.07 | 6.84 | 17.81 |
   | PLATE | 1.30 | 2.03 | 3.45 | 7.21 | 16.54 | 41.47 |
   | HALL | 1.79 | 2.91 | 5.01 | 9.59 | 21.83 | 54.88 |
   | SHIMMER | 0.99 | 1.35 | 1.77 | 2.22 | 2.64 | 2.91 |

   What it was before, same conditions: ROOM 0.65 / 0.91 / 1.48 / 2.88 /
   5.94 / 12.67, PLATE 1.28 / 1.99 / 3.32 / 6.56 / 13.64 / 27.06, HALL 1.78
   / 2.85 / 4.90 / 9.20 / 19.95 / 45.46, SHIMMER 0.98 / 1.33 / 1.74 / 2.17 /
   2.57 / 2.80. `FM1_RV_RT60CS` in `fm1_route.h` was regenerated to match;
   leaving it would have put the display 35% under the instrument.

   **What the 59 s got right.** All of its arithmetic. The round trip does
   multiply by `krt` twice (§1.1), the figure quoted *was* `krt²`, HALL's
   round trip *is* 7,657 half-rate samples — 827+1019+1709 through one half
   and 953+829+2320 through the other, del2's **tap** rather than its length
   — which is 347 ms at 22.05 kHz, and §1.6 on those numbers does give
   59.3 s. HALL measures **45.5 s**. That is 23% under the prediction, not
   the order of magnitude "far longer than anything the probe has reported"
   implies. The probe had simply never printed a time: `envelope()` printed
   twelve means of `|L|` over a 12 s window, which at a 45 s tail is a row
   of barely-falling numbers, and there was nothing for the arithmetic to
   disagree *with*.

   **Where the missing 23% went: the quantisers, and the fix is noise
   shaping. CLOSED, mostly.** `fx_rv_pack` truncated toward zero. That is
   the one rounding rule that cannot make the loop grow and it has to stay —
   round-to-nearest in a feedback loop is a limit cycle, measured — but it
   is also, for the same reason, a systematic loss of *magnitude*: up to one
   LSB per line write and six line writes a round trip. A fixed loss per lap
   is a growing *fraction* as the tail falls, so it shortened the tail in
   proportion to **laps per second**, not to loop gain. ROOM recirculates
   7.9 times a second (2,799 samples), PLATE 4.7 (4,715) and HALL 2.9
   (7,657).

   **`fx_rv_packe` and `fx_rv_mule` keep the residue** — one state word per
   quantiser — and add it into the next value through the same point, so
   `16·q[n] = v[n] + e[n-1] − e[n]`: the error is *differentiated*, its
   running sum is bounded by one unit for ever instead of accumulating at
   0.47 a write, and the quantiser itself still truncates toward zero and
   still never rounds up. Three quantisers were shaped, in this order of
   size: the six line writes a lap (≈ 3.0 units), the twelve Q12 multiplies
   a lap (≈ 0.37 units, which only *became* the floor once the packs were
   fixed), and the input gain — `fx_rv_mulq` now scales straight into Q4
   rather than dropping the four fractional bits and shifting them back in,
   which at −46 dBFS was 0.8 dB on a PLATE input nine line units tall. The
   DC blocker's own multiply is deliberately **not** shaped: its truncation
   is what makes it strictly contracting, and shaping it measured worse on
   both DC and the floor.

   Against the loop-gain prediction at DECAY 127 — `rt60_pred()` in
   `verb_probe.cc` now prints it beside the measurement:

   | at DECAY 127 | predicted | before | after |
   | --- | ---: | ---: | ---: |
   | ROOM | 21.68 s | 12.67 s (−42%) | 17.81 s (−18%) |
   | PLATE | 36.52 s | 27.06 s (−26%) | 41.47 s (**+14%**) |
   | HALL | 59.31 s | 45.46 s (−23%) | 54.88 s (−7%) |

   **PLATE's +14% is not the fix overshooting, and it is why the prediction
   is a reference rather than a target.** Each room has a fixed offset
   against this formula that is visible at DECAY 20, where the tail is one
   second and quantisation cannot be in it: ROOM −3% → +2%, PLATE **+13% →
   +15%**, HALL −3% → −2% — unchanged by the fix, because it is geometry.
   An allpass is not a delay of its own length; its group delay at low
   frequency is `L(1+g)/(1-g)`, which at the plate's denser `FM1_RV_KAPP` is
   5.7·L against the hall's 4.3·L, and the probe excites at 220 Hz.
   Measured against each room's own DECAY-20 offset, the knob-dependent
   shortfall — which is the fault — goes:

   | | before | after |
   | --- | ---: | ---: |
   | ROOM | −40% | −19% |
   | PLATE | −35% | −1% |
   | HALL | −21% | −5% |

   ROOM is the room with the most laps per second and it keeps the most
   residual, which is the same ordering the fault always had.

   The proof it is level-dependent loss and not loop gain is `rt60_level()`:
   the same tail excited **20 dB quieter** read shorter, which a decay set
   by a gain cannot do. The two must now converge, and they do — loud
   against quiet at DECAY 127, before → after:

   | | before | after |
   | --- | --- | --- |
   | ROOM | 12.67 / 6.37 (−50%) | 17.81 / 14.63 (−18%) |
   | PLATE | 27.06 / 10.49 (−61%) | 41.47 / 27.06 (−35%) |
   | HALL | 45.46 / 26.08 (−43%) | 54.88 / 46.50 (−15%) |
   | SHIMMER | 2.80 / 2.33 (−17%) | 2.91 / 2.78 (−4%) |

   At DECAY 60, where the tail spends far less time near the floor, they are
   within 6% everywhere and within 2.5% in three rooms of four: 1.48 / 1.25
   → 1.53 / 1.51, 3.32 / 2.71 → 3.45 / 3.25, 4.90 / 4.23 → 5.01 / 4.89,
   1.74 / 1.59 → 1.77 / 1.75.

   **What is left of it, and why no rounding rule removes it.** Twenty
   decibels down, the T30 fit's −35 dB point sits twenty decibels nearer the
   int16 line's own one-LSB floor — for a −26 dBFS burst into PLATE that is
   a tail of about five line units where the fit ends. Noise shaping makes
   the error unbiased; it cannot make the line wider. **More fractional bits
   in the line is the only thing that would, and it does not fit**:
   `FM1_FX_LINE` is 16,384 int16 = 32 KiB a channel, four channels is 128
   KiB of a 336 KiB `.pool` that already holds 191 KiB of engine, leaving 48
   KiB against the 128 KiB that doubling the width costs. The `s32` view
   that already exists in the union does not help either — HALL's geometry
   ends at word 8,180 and the pre-delay occupies 8,192 … 16,383, so the
   reverb needs all 16,384 words and the `s32` view has 8,192.

   The other two candidates are *not* implicated. The damping lowpass is a
   wire at DAMP 0 (`fm1_rv_klp(0) = 4096`), so a broadband RT60 and the
   loop's own time constant are the same thing there. The half-rate
   division was already in the 347 ms.

   **SHIMMER is a different mechanism and is not `krt` at all above the
   middle of the knob.** Its damping is pinned to `FM1_RV_KLPS = 0.90`
   whatever DAMP says, and the octave shifter sits in the loop tap with its
   own crossfade loss and makeup. The tail saturates: 1.74 s at DECAY 60 and
   2.80 s at 127, against the plate geometry's 36.5 s of bare loop gain. The
   published table says 2.80 s because that is what the instrument does.

   **What the table is accurate to, and what it is not.** Regenerated and
   printed against measured at all 24 points above, the worst error is
   **+2.8%** against T4's ±15%. Two honest limits:

   * **It is still calibrated for a −6 dBFS excitation, but the caveat is
     now a third of what it was.** A tail started 20 dB quieter used to run
     up to **43%** short of the figure (HALL at DECAY 127); it now runs up
     to **15%** short there, and at DECAY 60 the worst room is 6% against
     18%. The caveat is reduced, not removed, and what is left is the int16
     line's own floor rather than a rounding rule — see the quantiser
     section above. The excitation level therefore remains part of the
     table's specification rather than an incidental of the probe.
   * **T4's "no step larger than 2× between adjacent test points" is
     marginally missed at the top** — ROOM 80→100 is 2.06× and 100→127 is
     2.13×, HALL 100→127 is 2.28×. That is `fm1_rv_krt`'s squared curve, not
     the display; it is recorded here because the table now makes it
     visible, and it is a knob-mapping change rather than a labelling one.

   The remaining T4 clause that is still open: RT60 at the top of HALL and
   PLATE is longer than any musical use and longer than the 30 s the probe
   originally windowed, which is why `RT_SECS` is 70 and why `rt60()` carries
   a truncation guard — a Schroeder integral over a finite window falls to
   zero at the end of it whatever the tail is doing, and fitting into that
   measures the buffer.

7. **The damping coefficient was rate-scaled by hand and lands a quarter
   octave low.** `fm1_rv_klp` returns `1.0 … 0.45`, with the floor moved from
   0.30 to 0.45 for the half-rate move and a comment saying this "keeps the
   darkest setting where it was". By §1.8's rule `a' = a^(fs_old/fs_new)`:
   `klp = 0.30` is pole `0.70` = 2,503 Hz at 44.1 kHz; holding that corner at
   22.05 kHz needs pole `0.49`, i.e. `klp = 0.51`. The value used, 0.45, is
   pole 0.55 = **2,098 Hz**. Small, in the right direction, and now a number
   rather than a feeling.

8. **Diffusion coefficients are one value, not Dattorro's four.** A single
   `rv_kap` drives all four input diffusers and all four tank allpasses
   (signs alternating), against Dattorro's 0.75/0.75/0.625/0.625 on the input
   and 0.70/0.50 in the tank — and his tank-allpass coefficient is tied to
   the decay (`clip(decay+0.15, 0.25, 0.50)`), which this does not do. The
   DIFFUS control that rides on `rv_kap` is a real and good control; it is
   riding on a flat profile rather than on Dattorro's.

9. **Delay lengths are Clouds-derived, not Dattorro's.** Deliberate, bounded
   by the 16,384-word channel line, documented in the header, and legitimate.
   Recorded here so it reads as a choice. The HALL tank round trip is 347 ms
   against Dattorro's 725 ms — this is a room about half the size of the
   paper's plate, which is consistent with calling it a plate. All lengths are
   prime, so §2.1 is satisfied; T7 should still exist as a regression guard,
   because the next room added by hand is where it breaks.

10. **Dry path: the mix law is correct, the clamp is not free.** `il + (((wl -
    il) * mix) >> 7)` is exactly identity at `mix == 0`, which is the right
    form (§2.4) — but `il` is `fx_clamp(buf[2*i])` at `±8.0` full scale, so
    the dry is not *unconditionally* identical, only identical below the bus
    ceiling. Also, the half-rate boundary is correctly confined to the wet
    branch in `fx_rv_half`. T1 should be written to assert the integer
    equality rather than to assume it, and should be run with the bus driven
    above the clamp to document what happens there.

11. **Alias rejection is recorded as a ratio, not against a threshold.** The
    header reports 23% of wet energy below 8 kHz on a 15 kHz input before the
    `[1,2,1]/4` widening, and "about 6 dB" better after. 23% is −6.4 dB; 6 dB
    better is −12.4 dB, against T8's −40 dB. This may well be an acceptable
    engineering compromise for a tail — but it is 28 dB from the specified
    bar, and that should be a decision rather than a measurement that was
    taken and then left.

12. **Shimmer is outside the reference.** The octave-up crossfade in the loop
    tap is an extension beyond Dattorro, and the reasoning in the header for
    putting it *in series* with the loop tap rather than *beside* it (so the
    loop gain stays `krt²` whatever SHIMMER is set to) is correct and should
    be preserved by anything that reworks the tank. Note that it is also the
    one block in the loop that can generate DC and low-frequency junk the
    input never had, which makes gap 1 matter more here than elsewhere; T2 run
    on the SHIMMER room is the test for it.

---

## 6. The control surface

§1–§3 say what the reverb must *be*. This section says what the player may
*touch*, what each control costs in cycles, and which of them cannot be built
until a gap in §5 is closed. It is appended rather than folded in because §1–§5
are a target for the algorithm and this is a target for the panel; they are
judged by different measurements.

The comparison that prompted it is ValhallaVintageVerb, which exposes MIX,
DECAY, PREDELAY, DAMPING (HighFreq + HighShelf), BASS (BassFreq + BassMult),
SHAPE (Size + Attack), DIFF (Early + Late), MOD (Rate + Depth), EQ (HighCut +
LowCut), plus MODE and COLOR. Not all of it maps onto a figure-of-eight tank
running at half rate on an integer core, and the parts that do not are more
interesting than the parts that do.

### 6.0 What was verified in the code, and two findings

Everything in §6.2's cost column rests on reading `dsp/engine/fm1_rack.h`
rather than on estimating from the outside. Four things were checked and two
of them came back as faults.

**The two tank LFO rates are compile-time constants, as suspected.**
`FM1_RV_INC1 = 97390u` and `FM1_RV_INC2 = 58434u` are `#define`s, used in
exactly one place each — `c->rv_ph[0] += FM1_RV_INC1;` and the same for
`rv_ph[1]`, once per network sample. As 32-bit phase increments at the
network's 22,050 Hz they are **0.5000 Hz and 0.3000 Hz**, exactly as the
comment beside them claims. Promoting them to two `uint32_t` in `fx_chan_t`
costs **eight bytes of RAM and zero cycles per sample** — the add is already
being executed; only its operand changes. MOD RATE is free in the strongest
sense of the word.

> **Finding 1 — the two LFOs are in exact 5:3 lock, and the comment says they
> are not.** The comment reads "mutually irrational enough that the two never
> settle into a pattern". `58434 x 5 = 292170 = 97390 x 3`, exactly. 0.5 Hz
> and 0.3 Hz have a common period of **10.0 seconds**: the pair returns to its
> starting phase relationship ten times a minute, for ever. On a short tail
> this is inaudible. On a held drone with DECAY near the top it is a
> ten-second cycle in the tail's texture, and that is precisely the complaint
> that gets reported as "it breathes" or "it sounds like it's looping". The
> fix is one digit in one constant and it should be made whether or not MOD
> RATE is ever exposed. If MOD RATE *is* exposed, the two rates must be
> derived from one knob through a fixed **irrational-ish ratio** (something
> near the golden ratio, 1.618, rather than 5/3 = 1.667) so that the lock
> cannot be re-created at any knob position.

**The smear depths are the `FX_RV_SMEAR` table, and they are already
per-channel.** `FX_RV_SMEAR[RV_G_NGEO][3]` holds `{5,30,50}` / `{3,19,32}` /
`{2,12,20}` — read base, LFO depth, write point — and `fx_rv_setgeo` copies
all three into `c->rv_sm[]` whenever ROOM changes. The depth a knob would want
to scale is therefore **already a per-channel variable being read every
sample**. Scaling it at knob rate costs **zero cycles per sample**.

> **Finding 2 — LFO2's excursion is clamped, and has been flat-topped in every
> room.** The del2 tap is read at `(rv_tap2 << 8) + ((lfo * 100) >> 7)`, which
> asks for up to **99 samples** of excursion. `FX_RV_TAP2` leaves
> `len - 2 - tap2` samples of headroom: **67** in the hall (2389 − 2 − 2320),
> **69** in the plate and **69** in the room. `fx_rv_frac` clamps the integer
> offset to `len - 2`, so the request is cut short. The tap therefore stops
> moving for **38.5% of every LFO cycle in the hall and 37.1% in the plate and
> room** — well over a second out of every 3.33-second period, during which
> the modulation is doing none of the pole-sweeping §1.5 requires of it. The
> comment beside `FX_RV_TAP2` still says the bases leave "room for the LFO's
> 50", so the literal was raised from 50 to 100 at some point and the bases
> were not moved with it.
>
> A second-order consequence: the clamp applies to the integer offset only —
> the fractional part `o_q8 & 255` keeps cycling, so during the held portion
> the read **saw-tooths between taps `len-2` and `len-1`** instead of holding
> still. A probe should characterise that before anyone decides it is benign.
>
> This is why MOD DEPTH is free in cycles but not free in work: the knob's
> range must be derived from `len - 2 - tap2` per geometry, and 67 is the
> number, not 99.

**The other two claims in §5 were re-checked.** Gap 3 holds: `RV_AP1` is index
0 of `enum { RV_AP1, RV_AP2, RV_AP3, RV_AP4, RV_D1A, ... }`, the first of the
four *input* diffusers, and LFO1's smear is applied to it. Gap 2 holds:
`*wl = acc >> (FX_RV_Q - 1)` is one node per half and there are no other taps.

> **Gap 1 is stale and should be struck from §5 at the next edit of that
> section.** `fx_rv_dc()` exists, is a direct-form first-order blocker at
> `FM1_RV_KHP = 4090` (5.14 Hz), and is called **inside the loop, after the
> damping lowpass and before the tank allpasses**, once per half. That is
> exactly where §2.2 says it belongs. §6.3 depends on it being there: without
> it, BASS MULT is unsafe at any setting.

### 6.1 The sixteen slots

MIX occupies slot 1 for every effect type. Eight slots are in use. The
proposal fills the other eight and renames one.

*Numbered from one as a list, not as slot indices: `MIX` is row 1 and
**slot 0**. The slot numbers the device uses are in `FM1_FX_PN`.*

| # | Name | Range | At minimum | At maximum | Must NOT |
| --- | --- | --- | --- | --- | --- |
| 1 | `MIX` | 0…127 | dry, **bit-identical** (T1) | wet only | scale, filter or delay the dry at 0 — §2.4 |
| 2 | `ROOM` | ROOM / PLATE / HALL / SHIMMER (+ proposed SIZE steps, §6.5) | 3,034-sample loop, 14.5 laps/s | 8,180-sample loop, 5.4 laps/s | change the wet **level** between rooms by more than 1.5 dB (T5); leave the shifter running when it moves off SHIMMER |
| 3 | `DECAY` | 0…127 → `krt` 0.33…0.98, squared curve | shortest tail the loop length allows | longest | claim no time — §1.6, gap 6. The knob must publish an RT60 table or T4 cannot be run |
| 4 | `DAMP` | 0…127 → **shelf amount** 0…1 (today: the pole, 1.0…0.45) | a wire, exactly | full one-pole at `DAMPFRQ` | be a second DECAY. At 0 it must be bit-identical to no filter, which the present code guarantees and the shelf form must preserve |
| 5 | `DIFF-E` (was `DIFFUS`) | 0…127 → 0.30…0.86 around the room's own figure at 64 | audible discrete input echoes | maximum input smear | reach 1.0 — an allpass at unity is a resonator, not a diffuser |
| 6 | `SHIMMR` | 0…127, SHIMMER room only | plain tail | the loop tap is entirely octave | be added *beside* the loop instead of crossfaded *into* it — that makes two loop gains that sum (§5.12) |
| 7 | `PREDLY` | 0…127 → 0…186 ms | plate: walls inside the head | large hall | move the attack window — it and ATTACK stay independent |
| 8 | `ATTACK` | 0…127 → 0…186 ms of 4-tap spread | tank excited once | excited four times across the window | ramp the wet *level*; the 1:2:3:4-of-ten weights sum to unity and must keep doing so |
| 9 | `BASSMUL` | bipolar, 9 detents, 0.5x…3.2x the mid decay time, **centre exactly 1.00** | low end dies first — a small dead room | low end rings 3x the mids — a cathedral | let the loop gain reach 1.0 at **any** frequency; change the **mid** decay (T10) |
| 10 | `BASSFRQ` | 100 Hz…1 kHz, log | only the sub rings long | the whole bottom half rings long | go above ~1 kHz, where it stops being a size cue and becomes a tone control; go so low it fights the 5.14 Hz DC blocker |
| 11 | `DAMPFRQ` | 1 kHz…11 kHz, log | dark from the first lap | the shelf acts only at the very top | exceed the network's 11.025 kHz Nyquist, where a one-pole coefficient means nothing |
| 12 | `MODRATE` | 0.05…3.0 Hz, both LFOs from one knob at a fixed ratio | nearly static tank | fast enough to hear as movement | reach vibrato rates; land on a small-integer ratio of the shimmer's 10.8 Hz window rate; re-create the 5:3 lock of Finding 1 |
| 13 | `MODDEP` | bipolar, **centre = today's excursion** | static tank — the tail goes modal, and that is the control working | the geometry's full headroom: **67 samples** (hall), 69 (plate, room) | exceed `len - 2 - tap2` (Finding 2); step the tap without interpolation (§1.5) |
| 14 | `DIFF-L` | 0…127 around the room's figure; default tied to Dattorro's `clip(decay+0.15, 0.25, 0.50)` | the tank's echoes stay countable | maximum in-loop smear | reach 1.0; be driven from the same variable as `DIFF-E` (that is gap 8) |
| 15 | `HICUT` | 11 kHz…1 kHz, log, **top = bypass** | dark wet | full bandwidth, bit-identical to no filter | sit inside the loop (that is DAMP's job); touch the dry; be offered as the fix for T8's fold-down |
| 16 | `LOCUT` | 20 Hz…400 Hz, log, **bottom = bypass** | full bottom, bit-identical to no filter | thin wet that sits above the bass guitar | sit inside the loop (the DC blocker is already there and is not this) |

**If continuous SIZE ever ships** (§6.5 argues it should not, yet) it takes
slot 9 and `HICUT`/`LOCUT` merge into one bipolar `EQ` slot — centre bypass,
left a low cut, right a high cut. That is the only spare slot in the design
and it is worth knowing where it is.

#### What does not map, and why

* **MODE.** This *is* `ROOM`. It is capped at three geometries plus SHIMMER
  not for want of slots but because all four share one 16,384-word channel
  line, and the shimmer's pitch buffer is nailed to `FX_SH_B = 5062` —
  immediately above where the plate's lines end. More modes cost ROM (about
  52 bytes of tables per geometry) and hand work: §1.8's rescale rule forbids
  dividing an existing table, so every length in a new room must be *chosen*
  and then proved coprime by T7.
* **COLOR.** Does not map, and should not be attempted. VintageVerb's "1970s"
  is a deliberate downsample to 10 kHz bandwidth with its own alias character
  and noisier modulation. **We already have the artefact and not the control**:
  the network runs at half rate behind a `[1,2,1]/4` decimator measured at
  −12.4 dB of fold-down against T8's −40 dB bar (gap 11). Adding COLOR would
  mean building a *second, steeper* decimator so that the "clean" setting
  could exist — spending cycles to buy back something we never had. The dark,
  grainy character is reachable from the controls above as `DAMPFRQ` low +
  `MODDEP` high + `DIFF-L` low, which is a better answer than a mode switch
  because it is continuous.
* **SHAPE/Size.** See §6.5. Attack already exists as slot 8 and the header
  comment in `fm1_rack.h` already names Valhalla's Concert Hall behaviour as
  its source.
* **What VintageVerb does not have and we do: SHIMMER.** §6.8 is about keeping
  it.

### 6.2 Cost, per parameter

The deciding section. Numbers, not adjectives.

> **Do not rescale the budget constant below.** It is 1,393,152 because it
> was computed at 240 MHz, and the core actually runs at **360**
> (`docs/HARDWARE_ARCHITECTURE.md`, 2026-12-01). Every percentage in this
> section is nevertheless **correct as it stands**: each is an *emulator
> instruction count* over that constant, and the chain that turns it into a
> device figure — multiply by 1.92 — cancels the constant exactly. Rescale
> the budget to 2,089,728 and the four-channel case falls from "139.7%,
> impossible" to "93.1%, fits", `FM1_RV_MAX = 2` stops looking justified,
> and the cap comes out. It is justified. The hardware rows further down
> are TIMER4 wall-clock and are the authority over all of it.

**The accounting.** Budget is **1,393,152 cycles per 256-frame block** =
**5,442 cycles per frame** (`docs/SIGNAL_PATH.md` §8). The reverb network runs
at **half rate**, so there are **128 network samples per block** and a cost of
*n* cycles per network sample is `n x 128` cycles per block and `n / 2` cycles
per audio frame. The reverb channel measures **88,327 cycles/block** on the
emulator — **690 cycles per network sample**, 345 per frame, **6.3% of
budget**. Measured device cost has run about **2x** the emulator's instruction
count (`docs/ROADMAP.md` records 1.92x for the whole engine), so the honest
device figure for the channel as it stands is **~12.7%**.

> **That 88,327 is now 110,215, and the noise shaping of §5.6 is all of the
> difference.** Measured the same way —
> `scripts/measure-drone-cycles.sh TRIPLE_SAW FX_VERB` against the same
> script on the previous `fm1_rack.h`, one voice — the block went 216,838
> to 238,726 cycles: **+21,888 a block, +171 per network sample, +86 per
> audio frame**, for a channel now at **861 cycles per network sample, 431
> per frame, 7.9% of budget, ~15.8% on the device**. It is a **+24.8%** rise
> on the most expensive FX block there is.
>
> **The four-channel arithmetic is not the worst case, because four reverbs
> cannot be loaded.** `FM1_RV_MAX` is **2** and `fx_rack_type_ok` refuses the
> third — a cap that exists for precisely this reason, four channels having
> measured 139.7% of budget ("not expensive, impossible") and asserted by
> `test_mix.cc`. The worst load the rack will build is **two**, so the
> shaping costs 43,776 of the 104,500, not 87,552.
>
> **Measured on hardware** rather than inferred — firmware `FM-1_971`,
> telemetry rev 3, three voices sounding, reverbs loaded over the channel-5
> CC page:
>
> | load | peak block | of budget | late blocks |
> |---|---|---|---|
> | 3 voices, 2 reverbs | 81,924 ticks | 58.8% | 0 in 1,123 |
> | 3 voices, 4 reverbs *requested* | 82,645 ticks | 59.3% | 0 in 3,177 |
> | **3 voices, 2 reverbs + 2 delays** | **89,394 ticks** | **64.1%** | **0 in 1,138** |
>
> The first two rows agreeing within noise **is** the evidence that the third
> and fourth channels were refused: asking for four costs what two cost. But
> those refused channels keep whatever type they already held, so that row is
> **not** the worst case — the cap bounds reverbs, not line-using effects.
> `FX_USES_LINE` also covers `FX_CHORUS` and `FX_DELAY`, neither capped, and
> every channel owns its line unconditionally (`FM1_FX_LINE` 16,384 int16 =
> 32 KiB × 4 = 128 KiB, allocated whatever the type). The worst load the rack
> will build is therefore **two reverbs beside two delays**, and that is the
> third row: 64.1%, still nothing late.
>
> Budget 139,319 ticks; `UAC missed` 0; worst core-1 wait 148 ticks (6 µs).
> There is room on this list.
>
> Where it goes: thirty quantisers a network sample now carry a residue —
> twelve line writes (`fx_rv_packe`) and eighteen Q12 multiplies
> (`fx_rv_mule`) — at a load, an add, a subtract and a store each, about 5.7
> cycles apiece. Two cheaper variants were measured and both were rejected
> by the tests rather than by taste: leaving the four INPUT diffusers
> unshaped saves 5,800 cycles a block and puts T6's −46 dBFS bound back
> over at PLATE 1.08 dB and HALL 0.65 against 0.5, because those eight
> truncations are the input path's own floor; sharing one error word between
> an allpass's two multiplies instead of two saves 5,100 and costs 2.4 dB of
> DC margin at PLATE, which is the one thing the truncation was there to
> protect.

**The headroom.** The device sits at 85% with 3 voices and 4 FX. The remaining
15% is **209,000 device cycles per block ≈ 104,500 emulator cycles ≈ 408
emulator cycles per audio frame**, and that is the total for everything — every
FX channel, every voice, every future feature. Every row below is measured
against that number and not against the 1,393,152.

**Unit costs used.** On the integer core, from the shape of the existing code:
a one-pole with saturation (`fx_rv_muls` + sub + add + store) ≈ **14**
instructions; a bare Q12 coefficient multiply with its sign branch ≈ **6**; an
add or shift ≈ **1–2**; a `fx_rv_at` indexed line read ≈ **5**; a fractional
read (`fx_rv_frac`, two indexed reads plus the interpolation) ≈ **26**. These
reproduce the measured 690 for the whole network to within about 10%, which is
the accuracy the ranking needs.

| # | Parameter | Cyc / net smp | / frame | / block (emu) | % bud emu | % bud dev | Class |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| 14 | `DIFF-L` split from `DIFF-E` | **0** | 0 | 0 | 0.00% | 0.00% | **free** |
| 12 | `MODRATE` | **0** | 0 | 0 | 0.00% | 0.00% | **free** |
| 13 | `MODDEP` | **0** | 0 | 0 | 0.00% | 0.00% | **free** |
| — | Tank modulation moved inside (gap 3) | **0** | 0 | 0 | 0.00% | 0.00% | **free** |
| 11 | `DAMPFRQ` (coefficient only, once DAMP is a shelf) | **0** | 0 | 0 | 0.00% | 0.00% | **free** |
| 10 | `BASSFRQ` (coefficient only, once the shelf exists) | **0** | 0 | 0 | 0.00% | 0.00% | **free** |
| 4 | `DAMP` as a shelf (1 mul + 1 sub + 1 add, x2 halves) | **18** | 9 | 2,304 | 0.17% | 0.33% | cheap |
| 9 | `BASSMUL` (1 one-pole + 1 mul + 1 add, x2 halves) | **44** | 22 | 5,632 | 0.40% | 0.81% | cheap |
| 15 | `HICUT` (1 one-pole x 2 channels, at half rate) | **28** | 14 | 3,584 | 0.26% | 0.51% | cheap |
| 16 | `LOCUT` (1 one-pole x 2 channels, at half rate) | **28** | 14 | 3,584 | 0.26% | 0.51% | cheap |
| — | Input bandwidth filter (gap 4, not a slot) | **14** | 7 | 1,792 | 0.13% | 0.26% | cheap |
| 9alt | Continuous `SIZE`, fractional taps (del1 becomes fractional) | **21** | 10 | 2,688 | 0.19% | 0.39% | cheap in cycles, dear in calibration |
| — | Multi-tap output, **reduced** to 3 taps/side (gap 2) | **60** | 30 | 7,680 | 0.55% | 1.10% | moderate |
| — | Multi-tap output, **Dattorro's 14** (gap 2) | **140** | 70 | 17,920 | **1.29%** | **2.57%** | **expensive** |
| — | Three-band Jot absorption instead of one shelf | **~84** | 42 | 10,752 | 0.77% | 1.54% | **does not fit** (and wants 2 more slots) |
| — | Output EQ at **full** rate instead of half | **+56** | +28 | +7,168 | 0.51% | 1.03% | **does not fit, and buys nothing** |

**Ranked by value per cycle.**

1. `DIFF-L` — free, and it closes gap 8. A single `rv_kap` driving all eight
   allpasses is one number doing two jobs; Dattorro's are 0.75/0.625 on the
   input and 0.70/0.50 in the tank, and the tank's is tied to the decay.
   Infinite value per cycle, because the denominator is zero.
2. `MODDEP` — free, and fixing Finding 2 is required to build it, so the knob
   pays for a correctness fix on its way in.
3. `MODRATE` — free, and fixing Finding 1 is required to build it.
4. `BASSMUL` + `BASSFRQ` — 44 cycles/network sample for the single largest
   change in perceived size available anywhere on this panel. §6.3 argues it
   at length.
5. `DAMP` as corner + amount — 18 cycles/network sample to stop the brightness
   control also being a decay control.
6. `HICUT` — 28, and it will be the most-used control on the list by a player
   fitting a reverb into a mix.
7. `LOCUT` — 28, same argument, used less often.
8. Multi-tap output, reduced — 60, and it is the only thing on the list that
   buys early reflections and real L/R decorrelation at once.
9. Continuous `SIZE` — 21 cycles buys the engine change; the calibration is
   the cost and it is not counted in cycles (§6.5).

**The recommended set is items 1–7: 118 cycles per network sample = 59 per
frame = 15,104 cycles per block = 1.08% of budget on the emulator, 2.17% on
the device.** That is **14.5% of the 408-cycle-per-frame headroom**, for one
reverb channel.

**What does not fit, stated plainly.**

* **Dattorro's full fourteen taps.** 2.57% of device budget per reverb channel,
  on top of the 12.7% the channel already costs. Alone it is affordable; with
  the recommended set it takes the channel to 17.4% device and consumes 31% of
  all remaining headroom for one effect. **Build the reduced 3-taps-per-side
  version or none.**
* **Four reverb channels with the full control surface.** 4 x 2.17% = 8.7%, or
  **58% of everything left**, and that is before the taps. The honest cap is
  **one reverb channel with the full surface, or two with the output EQ
  bypassed** — and the EQ's bypass must therefore be a real compare-and-skip
  (§6.1 slots 15/16), not a unity coefficient.
* **Per-band (3-band) frequency-dependent decay**, the full Jot absorption
  filter. 1.54% device *and* two more slots that do not exist. The one-shelf
  approximation in §6.3 is what fits.
* **Output EQ at full rate.** Costs double and filters a band the half-rate
  network has already removed at 11 kHz.
* **Continuous `SIZE` that rescales the delay lines at run time.** Not a cycle
  problem — see §6.5.

### 6.3 BASS MULT: the one most worth understanding

A multiplier on the decay time *below* a crossover frequency. Above the
crossover the tail lasts what DECAY says; below it, longer (or shorter).

**Why it is the size cue.** Room acoustics has a name and a number for this.
Beranek's **bass ratio**, `BR = (T125 + T250) / (T500 + T1000)`, is the only
widely-used single figure that separates a large hall from a small one at the
*same* reverberation time. Concert halls described as warm sit at BR ≈
1.1–1.25; a dry studio room sits at or below 1.0. The physical cause is that
air absorption and most surface absorption rise with frequency, and a large
room gives sound more surface encounters and more metres of air before it dies
— so the high end is removed faster in absolute terms but the low end is barely
touched at all. A listener reads the *ratio*, not the absolute time: a 2-second
tail with BR 0.9 sounds like a big plate, and a 2-second tail with BR 1.3
sounds like a building. **DECAY alone cannot produce that distinction, because
DECAY is one scalar and the distinction is a slope.**

Dattorro's plate has BR well below 1 by construction. The only
frequency-dependent element in the tank is the damping *lowpass*, which can
make the top die faster and can never make the bottom live longer. That is
correct for a plate and it is exactly why a plate sounds like a plate. A
control that can push BR above 1 is a control that can make the same tank sound
like a room.

**Where it belongs in a figure of eight.** Three placement constraints, and all
three are forced rather than chosen.

1. **In series with the decay multiply, in *each* half — twice per round trip,
   not once.** The decay scalar `krt` is applied once per half
   (`acc = apout + t2*krt` and the mirror), so a signal meets it twice before
   it returns. Putting the shelf in one half only gives the two halves
   different low-frequency decay times, and because L and R are built from the
   two halves, the stereo image would split by frequency — the bottom of the
   tail would sit on one side. Both halves, same coefficients.
2. **At the node that already carries the loop's frequency-dependent gain**:
   after the damping lowpass, where `rv_lp[h]` already lives. Putting all the
   loop's frequency shaping at one node keeps the per-lap transfer function
   something you can write down.
3. **Before the DC blocker, never after it.** This is the safety argument and
   it is not optional. A low shelf with gain `m > 1` at DC raises the loop's
   gain at 0 Hz above the gain everywhere else, and §2.2 already establishes
   that every element in this tank is unity at DC. The DC pole is therefore the
   *first* thing that runs away when `m` goes up. `fx_rv_dc()` — verified
   present, 5.14 Hz corner, inside the loop, immediately after the damping
   filter — caps the 0 Hz gain at zero regardless of `m`. **BASS MULT is only
   safe because that blocker exists**, which is why §6.0 flags gap 1 as stale:
   anyone reading §5 and concluding there is no DC blocker would also conclude
   this control cannot be built.

So the order inside each half becomes:

```
   sum -> damping LP -> BASS SHELF -> DC blocker -> tank allpasses -> delay
```

**What filter it needs: a low *shelf*, not a lowpass.** Built from the one-pole
that is already the cheapest filter in the file:

```
    lo  = lp(x)                       one pole, corner = BASSFRQ
    y   = x + (m - 1)*lo              gain m at DC, gain 1 at HF
```

One state, one coefficient for the corner, one for `(m - 1)`. At `m = 1` the
second term is zero and the shelf is a wire — which is what makes the centre
detent exactly neutral and makes T12's bit-exactness achievable. A *lowpass* in
this position would attenuate the mids to boost the lows relatively, which is a
different and worse thing: it would move the mid decay, which is the one
behaviour §6.1 forbids this control.

**The knob must be calibrated in the time ratio, and the gains involved are
tiny.** This is the same trap as §1.6's DECAY, one level deeper. Jot's
formulation (*Digital delay networks for designing artificial reverberators*,
AES 90th, 1991) gives the absorbent filter directly: for a delay of `m` samples
and a target `RT60(f)`, the filter's magnitude must be

```
    |H(f)| = 10^( -3*m / (fs * RT60(f)) )
```

Applying that to our figure of eight, where the round-trip gain is `krt^2`
(§1.1), the ratio of low-band to mid-band reverberation time is

```
    RT60_low / RT60_mid  =  log(krt) / log(krt * m)
```

Solve it for a target ratio `r` and the numbers come out small. At `krt = 0.90`
a doubling of the bass decay (`r = 2`) needs `m = 1.054` — a **5.4% gain
lift**. At `krt = 0.98` the same doubling needs `m = 1.010`, **one percent**.
The usable range of `m` is a thin shell just above 1.0 whose thickness depends
entirely on where DECAY is set, and a knob that hands `m` to the player
directly is a knob that does nothing at one end of DECAY and oscillates at the
other.

**Therefore it is a two-dimensional table, generated offline.** A
`FM1_RV_BASS[128][9]` of Q12 values — 128 DECAY positions by 9 detented BASSMUL
ratios (0.5, 0.63, 0.79, **1.00**, 1.26, 1.59, 2.0, 2.5, 3.2) — giving the
low-band loop gain `krt_low` directly. 2,304 bytes of ROM, one lookup at knob
rate, nothing per sample, and the generator clamps every entry to
`krt_low <= 4055` (0.99) so that no combination of the two knobs can put the
low band's loop gain at unity. The generator belongs beside
`scripts/gen_rv_dcomp.py` and for the same reason: the arithmetic is where it
can be read, and the engine does a lookup.

Nine detents rather than 128 steps because this is a *ratio* control. Players
set bass ratios in halves and doubles; nobody asks for 1.31.

### 6.4 The other three that need argument

**DAMPING as two controls.** A one-pole lowpass has one parameter, and that
parameter is both "where" and "how much" at the same time — the response falls
6 dB/octave above the corner and keeps falling for ever. There is no setting
that means "take 3 dB off the top and leave it there". Inside a loop that
matters more than outside one, because §1.6's per-lap argument cuts both ways:
twenty laps of a gentle filter is a steep one, and twenty laps of a filter that
never stops falling is a tail with no top at all after a second.

Splitting it is the standard high shelf:

```
    y = x + a*(lp(x) - x)             a = DAMP amount, 0..1
```

`a = 0` is a wire (and must be bit-identical to one, preserving the property
`fm1_rv_klp`'s comment already insists on); `a = 1` is today's full one-pole;
the corner is `DAMPFRQ`. One extra multiply and one extra add per half, 18
cycles per network sample for both.

What this buys is that **DECAY starts meaning the mid-band time**. Today,
turning DAMP up shortens the tail at every frequency the filter reaches, so
DAMP is partly a decay control and the two knobs cannot be set independently —
which is exactly the failure §6.1 forbids. With a shelf, the HF loss per lap
settles at `(1-a)` instead of running to zero, and T10's "mid decay must not
move" measurement becomes meaningful for both DAMP and BASSMUL.

**DIFFUSION split into EARLY and LATE.** Gap 8 records that one `rv_kap` drives
all four input diffusers *and* all four tank allpasses, with the signs
alternating. These are two different jobs:

* The **input** chain (`RV_AP1…AP4`, outside the loop) turns the transient into
  a cloud once. Its coefficient sets how much of the original attack survives
  into the tank — low values leave a recognisable click, high values leave a
  puff of air. This is what Valhalla calls Early.
* The **tank** allpasses (`RV_D1A/B`, `RV_D2A/B`, inside the loop) are applied
  on *every lap*. Their coefficient compounds, so it sets how fast echo density
  multiplies and therefore whether a long tail is smooth or grainy. This is
  Late, and Dattorro ties it to the decay —
  `decay_diffusion_2 = clip(decay + 0.15, 0.25, 0.50)` — because a long decay
  gets more laps in which to ring and wants more smearing per lap, while a
  short one wants less, since at short decays the diffusion *is* the sound.

Cost: **zero cycles per sample.** One more `int32_t` in `fx_chan_t`, one more
case in `fx_chan_set_slot_q8`, and the four tank calls read `rv_kapl` instead
of `rv_kap`. The multiplies are already being executed. `DIFF-L`'s centre
detent should be Dattorro's decay-tied value rather than a constant, so that
leaving the knob alone gives the paper's behaviour and moving it is a
deliberate departure.

**MODULATION rate and depth.** Free, per §6.0, with two prerequisites that are
really bug fixes (Findings 1 and 2) and one that is a gap (gap 3, §6.6).

Ranges: `MODRATE` 0.05–3.0 Hz with both LFOs driven from one knob through a
fixed non-rational ratio. Two independent rate knobs are a worse control, not a
better one — the player cannot hear two LFO rates in a reverb tail, they can
only hear whether the tail is locked or not, and two knobs make locking
reachable. `MODDEP` bipolar with **centre at today's excursion**, running down
to a genuinely static tank and up to the geometry's headroom (67 samples in the
hall = 3.0 ms at 22.05 kHz, which is deep).

**Output EQ: outside the loop, inside the wet branch, at half rate.** Three
decisions, each with a reason:

* **Outside the loop.** A high cut inside the loop is a damping control, and
  DAMP already is one. Two controls doing the same thing at different points in
  the same loop is how a panel becomes unsettable.
* **Inside the wet branch.** Putting it after the mix would filter the dry and
  break T1's bit-identity, which §2.4 makes absolute.
* **At half rate**, i.e. applied to `wl`/`wr` inside `fx_rv1` before
  `fx_rv_half` interpolates them. Half the cycles, and a HICUT has nothing to
  do above 11 kHz because the half-rate network has already removed it.

Both must bypass by **compare-and-skip at their neutral end**, not by a unity
coefficient: a one-pole at a "neutral" corner is never exactly unity in integer
arithmetic, and T12 is an integer test.

One warning worth putting in writing: **HICUT must not be offered as the answer
to gap 11.** It will make the fold-down measured by T8 quieter and will not
make it less wrong, and the difference matters because the alias products land
at 7 kHz, inside the band HICUT would be used to shape rather than above it.

### 6.5 SIZE: continuous, or a set of geometries?

§1.8's rescale rule is the constraint: delay lengths scale with time, then
**move to the nearest prime** and **re-verify pairwise coprimality**, and §2.1
says what happens when that is skipped — coincident modes ring longer than the
rest of the tail and the tail acquires a note.

**Continuous SIZE by rescaling the lines cannot be done at run time.** Four
reasons, in order of how final they are:

1. **There is no run-time prime search.** Snapping to the nearest prime is a
   table lookup or a sieve, and neither belongs in a knob handler on this core.
   A table of pre-snapped lengths *is* a set of pre-computed geometries, which
   is the answer this section arrives at.
2. **Primes are not dense enough for "continuous" to be true.** Near the hall's
   1,709-sample line, consecutive primes are 10–20 apart. A SIZE knob that
   snapped the lines would move the loop in steps of roughly 1% — audible as a
   step, not a sweep. The word "continuous" would be a lie on the panel.
3. **Changing a line's length invalidates its contents.** `rv_c[n]` indexes
   modulo `rv_len[n]`; changing the length re-points every read in the line at
   a sample written at a different time. The result is a burst of broadband
   noise, not a smooth size change.
4. **The level calibration is per geometry and was measured, not derived.** This
   is the one that actually decides it. `FM1_RV_GAIN` is `{819, 300, 250}` and
   the comment beside the room's 250 records that **170 was the arithmetic
   estimate and it came back at 0.58x dry against the others' 0.85** — "the
   relationship between loop length and settled level is not linear". On top of
   that, `FM1_RV_DSTR` is per *room* and `FM1_RV_DCOMP` is normalised at
   DECAY 100. A continuous SIZE therefore needs a **two-dimensional measured
   calibration (size x decay)**, or it will fail T5 the moment it moves. That
   is not a cycle cost and it cannot be estimated away; it is a measurement
   campaign.

**What *is* achievable, and it is worth having.** A limited continuous SIZE by
**moving the read taps of the two long delays**, leaving every line length
alone:

* `RV_DEL2` is already read fractionally, at `rv_tap2` with the LFO on top.
* `RV_DEL1` is read with `FX_RV_TAIL` — the oldest sample, delay exactly `len`.
  Making it fractional too costs about **21 cycles per network sample** (a
  `fx_rv_frac` at ~26 replacing a tail read at ~5).
* Scale both taps by the same factor over, say, **0.60x…1.00x**. The lines stay
  their prime lengths; only the portion of them in use changes.
* Coprimality survives, and for a better reason than luck: with fractional taps
  the **effective lengths are not integers**, so §2.1's exact mode-coincidence
  condition — `k1/L1 = k2/L2` for small integers — is not satisfiable in the
  first place. The same ratio is held between the two halves throughout, so
  their relationship is exactly the one the geometry was chosen for.
* The allpasses do **not** scale. Musically this is defensible and is close to
  what Valhalla's Size does at the short end: the room gets smaller while the
  diffusion stays where it was, so a small setting is dense and tight rather
  than merely short.

It still needs the size x decay level calibration of point 4 — but over a
0.6–1.0 range on a *fixed* geometry that is one table per room rather than a
redesign, and T14 is written to decide whether it passes.

**Recommendation.** Ship SIZE first as **more entries in `ROOM`** — additional
pre-computed geometries, each with hand-chosen primes, a T7 check and a
measured gain. That costs **zero cycles** and about 52 bytes of ROM per
geometry. Promote it to a continuous slot-9 control only after the level model
of §2.3 and gaps 5/6 are settled, because until DECAY claims a time (gap 6)
there is nothing for SIZE to be measured against.

### 6.6 Which controls require a gap to be closed first

The implementation order is only honest if it names its dependencies. Each row
is a proposed control and the §5 gap it waits on.

| Control | Blocked on | Why, exactly |
| --- | --- | --- |
| `DIFF-L` | **nothing** | Closes gap 8 itself. Ship first. |
| `MODRATE` | **nothing** (but fix Finding 1 with it) | The increments already exist; only the 5:3 lock has to go. |
| `MODDEP` | **gap 3**, and Finding 2 | The knob is free; its *meaning* is not. LFO1 smears `RV_AP1`, an **input** diffuser. §1.5 is explicit that modulating the input stage does not move the tank's poles and is not a substitute. A DEPTH knob on LFO1 as wired today is a depth knob on input smear — it will be turned up by a player chasing a metallic tail and it will not help. Move the modulation into the tank first, then the knob means what the label says. The move itself is free. |
| `DAMP` split | **nothing**, but read gap 7 | Gap 7 records that the present floor lands a quarter octave low (2,098 Hz where the rate-scaling rule gives 2,503). Re-deriving the corner is part of building `DAMPFRQ`, so the two should be done together or the new knob inherits the old error as its calibration. |
| `BASSMUL` / `BASSFRQ` | **gap 6**, hard | A multiplier on the decay time cannot be calibrated against a decay time nobody has measured. §5.6 records that the arithmetic predicts RT60 ≈ 59 s at DECAY 127 and the probe reports nothing like it, and that **nobody currently knows which is wrong**. The `FM1_RV_BASS` table of §6.3 is generated from `log(krt)`; if `krt` is not what sets the decay time, the table is generated from the wrong variable. **Run T4 before writing the generator.** |
| `BASSMUL` | gap 1 — **already closed** | Verified: `fx_rv_dc` is present, inside the loop, after the damping filter. §5's gap 1 is stale. Without it this control would be unbuildable at any setting above 1.0. |
| `HICUT` / `LOCUT` | **nothing** | But see gap 11: neither is the fix for fold-down. |
| `SIZE`, continuous | **gaps 5 and 6**, hard | Needs the level model to be a *function* rather than a per-room measured constant. Gap 5 is now closed and answers half of this: the `sqrt(1-krt^2)` vs `sqrt(1-krt^4)` question is fixed in `FM1_RV_DCOMP`, and the per-room `FM1_RV_DSTR` fractions are measured NOT to be room physics -- the boost side is 4096 / 4032 / 3904 across three very different geometries, which is one number. What is per-room is the CUT side (`FM1_RV_DSTC`, 2368 / 2176 / 1408), and that tracks RT60 rather than size, so a continuous SIZE would need it as a function of the resulting decay time. |
| `DIFF-E`, as an *early reflection* control | **gap 2** | The input-diffusion coefficient works today and will change the sound today. What it cannot do today is behave like Valhalla's Early, because there is **no early-reflection structure at all** — §5.2 and §1.7. Early vs Late only becomes two audibly separate controls once there are short output taps for the early energy to arrive on. **T13 is the test that decides whether the split is real, and it will fail on the present single-tap output.** |
| Multi-tap output (gap 2 itself) | nothing, but 2.57% device for the full fourteen | The enabler for `DIFF-E`-as-early, for SIZE's size cue, and for the L/R decorrelation T3 measures. Build the reduced 3-taps-per-side version at 1.10%. |

**Recommended implementation order.**

| Step | What | Cyc/net smp | % budget (device) | Gate |
| --- | --- | ---: | ---: | --- |
| 0 | Fix Findings 1 and 2; strike gap 1 from §5 | 0 | 0.00% | T3 (ZCR stability), then T15 |
| 1 | `DIFF-L` split (closes gap 8) | 0 | 0.00% | T13 (expected to fail its early half until step 9) |
| 2 | Move LFO1 into the tank (closes gap 3) | 0 | 0.00% | T3, T15 |
| 3 | `MODRATE`, `MODDEP` | 0 | 0.00% | T9, T11, T15 |
| 4 | **Run T4.** Publish knob → RT60 (closes gap 6) | 0 | 0.00% | T4 itself |
| 5 | `DAMP` shelf + `DAMPFRQ` (closes gap 7) | 18 | 0.33% | T9, T10's mid-decay half |
| 6 | `BASSMUL` + `BASSFRQ` | 44 | 0.81% | T10, T5, T15 |
| 7 | `HICUT` + `LOCUT` | 56 | 1.03% | T12, T1 |
| 8 | SIZE as extra `ROOM` geometries | 0 | 0.00% | T7, T5 |
| 9 | Multi-tap output, 3 per side (partly closes gap 2) | 60 | 1.10% | T3, T13 |
| 10 | Continuous `SIZE`, only if steps 4 and 8 settled the level model | 21 | 0.39% | T14 |
| | **steps 1–7 (the recommended set)** | **118** | **2.17%** | |
| | **steps 1–9** | **178** | **3.27%** | |
| | steps 1–10 | 199 | 3.66% | |

Steps 0–4 cost nothing and are where most of the value is. That is not a
coincidence: the controls that are free are free because the arithmetic is
already being executed on a constant, and a constant that is already being
multiplied is the cheapest knob in any engine.

### 6.7 Acceptance tests for the new controls

Same style as §3. Signals come from `dsp/host/saw_probe.cc`'s bin-aligned
additive saw unless stated otherwise; §3.0's rules about bin-alignment,
band-limiting, level and settling apply unchanged. Every test reports its
measured number, not PASS/FAIL alone (§3, Reporting).

---

#### T9 — Every new control is monotonic and click-free

**Setup.** MIX = 127, every room. One control at a time; all others at default.

**Signal.** The bin-aligned saw at −12 dBFS, continuous. Step the control under
test from 0 to 127 in single steps, 50 ms apart, then back down.

**Measure.**
1. A per-control monotone metric, sampled over the 40 ms before each step:
   `BASSMUL` → T30 at 110 Hz; `DAMP`/`DAMPFRQ`/`HICUT` → spectral centroid of
   the wet; `LOCUT` → energy below 200 Hz; `DIFF-E`/`DIFF-L` → crest factor in
   their own window (T13); `MODRATE` → the modulation sideband spacing around
   the 10th harmonic; `MODDEP` → the sideband *width*; `SIZE` → the measured
   round trip (T14).
2. **Click:** `max |out[n] - out[n-1]|` in the 2 ms **after** each step,
   against the same quantity in the 10 ms **before** it.

**Pass.**
* The metric is monotone across the sweep with **at most one reversal**, and
  any reversal is smaller than the metric's own standard deviation measured
  over a 40 ms window at a fixed setting.
* **No step produces a `max |Δ|` more than 2.0x the pre-step `max |Δ|`.** That
  is the click threshold, and it is deliberately tight: a coefficient that
  changes instantly inside a loop with gain 0.98 is heard as a tick that then
  rings for the length of the tail.
* The down-sweep's metric matches the up-sweep's at every setting to within
  **0.5 dB or 2%** of the metric's range. Hysteresis here means a knob handler
  with state in it.

---

#### T10 — BASS MULT changes the low decay and not the mid

The test the control exists for.

**Setup.** MIX = 127, DAMP = 0, DECAY fixed at 80, `BASSFRQ` at its default
(500 Hz). Every room. `BASSMUL` at its minimum detent (0.5x), **centre
(1.00)** and maximum (3.2x).

**Signal.** Two bursts, measured in **separate runs** — the Schroeder
integration of T4 is per band and cannot be run on a mixed signal. Each is
500 ms at −6 dBFS followed by 20 s of silence: one at **110 Hz** (below the
crossover), one at **1 kHz** (above it).

**Measure.** T4's Schroeder backward integration and T30 fit on each tail,
giving `RT60_low` and `RT60_mid`, and their ratio.

**Pass.**
* At **centre**: `RT60_low / RT60_mid = 1.00 ± 0.10`, and both within T4's own
  ±15% of the published DECAY-80 figure. A centre detent that is not neutral is
  a fault in the table, not a tuning choice.
* At **maximum**: ratio **≥ 1.8**. At **minimum**: ratio **≤ 0.6**.
* **`RT60_mid` must not move by more than ±10% across the whole `BASSMUL`
  range.** This is the pass/fail that distinguishes a bass multiplier from a
  second decay knob, and it is the one most likely to fail — a shelf
  implemented as a lowpass will fail it by construction.
* The fit's `r² ≥ 0.98` on both bands at every setting (T4's criterion). A low
  `r²` on the 110 Hz tail at maximum means the low band is approaching unity
  loop gain and the `FM1_RV_BASS` clamp is too loose.
* **Crossover sanity:** repeat the 110 Hz burst with `BASSFRQ` at its minimum
  (100 Hz), where the test tone is now *above* the crossover. The ratio must
  return to **1.00 ± 0.10** at every `BASSMUL` setting. If it does not, the
  shelf's corner is not where the knob says.

---

#### T11 — MOD DEPTH at centre is bit-identical to today

`MODDEP` is bipolar with **centre = today's excursion**
(`FX_RV_SMEAR[geo][1]` for LFO1 and the literal 100 for LFO2, after the
Finding-2 re-derivation). "Depth 0 is today" is only achievable if the knob is
centred there; a unipolar knob whose zero is today cannot also reach a static
tank, and a static tank is a thing worth being able to hear. Build the
reference capture from the current engine first.

**Signal.** A single full-scale impulse, then 10 s of silence. Then repeat with
the §3.0 saw. Both channels. ROOM × {ROOM, PLATE, HALL, SHIMMER} × DECAY ×
{40, 80, 127}.

**Pass — part A.**
* `out[n] == ref[n]` **exactly**, every sample, every channel, every
  combination. Integer equality, no tolerance, as T1.
* The LFO phase accumulators must still advance at centre, or the state
  diverges and this test will catch it on the second of the twelve
  combinations rather than the first.

**Part B — the knob reaches a real zero.** At `MODDEP` = minimum, with DECAY at
127 and DAMP 0, T3's zero-crossing-rate measurement must show the failure §2.5
describes: **ZCR standard deviation across windows below 5% of its mean**, i.e.
a locked, modal tail. That is the control working, not a regression. A minimum
setting that still produces a drifting ZCR means the LFO term is not actually
reaching zero.

**Part C — Finding 2 is fixed.** Log the del2 tap offset for one full LFO
period at maximum depth. **No sample of it may equal `len - 2`.** The present
engine fails this for 38.5% of each cycle in the hall and 37.1% in the plate
and room.

---

#### T12 — Output EQ at neutral does not touch the wet

**Setup.** MIX = 127, `HICUT` at maximum (11 kHz), `LOCUT` at minimum (20 Hz) —
both neutral. Every room, three decays.

**Signal.** The bin-aligned saw, settled per §3.0, plus a separate impulse run.

**Measure.**
1. `max |out[n] - ref[n]|` against a build with the EQ code compiled out.
2. Per-harmonic response `R(n)` as in T2.
3. Wet RMS over the measurement frame.

**Pass.**
* **Sample difference exactly 0.** Achieved by a compare-and-skip, not by a
  unity coefficient; a one-pole at a nominally neutral corner is never unity in
  Q12 and will fail this by a few LSBs per sample — which then recirculates.
* Every harmonic **0.00 dB**; wet RMS difference **0.00 dB**.
* And with MIX = 0, T1 still passes bit-exactly at every EQ setting — the EQ
  must be incapable of reaching the dry.

---

#### T13 — EARLY and LATE diffusion are two controls, not one

**Setup.** MIX = 127, DECAY long, DAMP 0. Every room.

**Signal.** A single full-scale impulse, then 4 s (T3's signal).

**Measure.** T3's crest factor, in two windows: **0–30 ms** (early) and
**200–400 ms** (late), each as the mean of its 10 ms sub-windows.

**Pass.**
* Sweeping `DIFF-E` from minimum to maximum changes the **0–30 ms** crest by
  **≥ 1.5** and the **200–400 ms** crest by **≤ 0.5**.
* Sweeping `DIFF-L` does the reverse: **≥ 1.5** in the late window, **≤ 0.5**
  in the early one.
* If both knobs move both windows by similar amounts, they are one control
  wearing two labels and the split has not been built.

**Expected to fail its early half until gap 2 is closed**, and that is the
point of writing it down now: with one output tap per half there is no early
structure for `DIFF-E` to shape, so the 0–30 ms window will barely respond.
Record the number, ship the control anyway (it is free and it does change the
tank's input), and re-run when the taps land.

---

#### T14 — SIZE is monotone in round-trip time and neutral in level

Only applicable if §6.5's continuous SIZE is built.

**Setup.** MIX = 127, DECAY fixed at 80, DAMP 0. SIZE at 0, 32, 64, 96, 127.

**Signal.** Impulse for the round trip; the §3.0 saw for the level.

**Measure.**
1. **Round trip:** autocorrelation of the impulse tail, first peak above 50 ms.
2. **Level:** output RMS over a 4 s settled frame, per T5.
3. T7's coprimality check does not apply (lengths are unchanged) but the
   **effective** tap offsets must be logged, and the two long delays' tap ratio
   must be constant across the sweep to within one sample.

**Pass.**
* Measured round trip within **±2%** of the value computed from the tap
  positions, at every setting, and **monotonically increasing** with the knob.
* **Level spread across the whole SIZE range ≤ 1.0 dB** at fixed DECAY — T5's
  threshold, applied to the new axis. This is the criterion that decides
  whether continuous SIZE ships at all (§6.5, point 4). A spread above 1.0 dB
  means the size × decay calibration has not been done, not that SIZE needs
  trimming.
* T3's crest and ZCR criteria still pass at every SIZE setting. A shortened
  loop that goes modal is the §2.1 failure arriving through the back door.

---

#### T15 — SHIMMER invariance: the regression guard

**The most important test in this section**, and the cheapest.

**Setup.** ROOM = SHIMMER. **Every new control at its default/centre.**
SHIMMR × {0, 64, 127} × DECAY × {40, 80, 127} × DAMP × {0, 64}.

**Signal.** A full-scale impulse, then **10 s** — long enough for the octave to
climb through several generations and for the damping to stop it.

**Pass.** `out[n] == ref[n]` **exactly**, both channels, every sample, against
the pre-change build.

**Any new control that cannot hold this at its default is not ready to ship.**
Not "sounds close". Equal. §6.8 is the reason.

---

### 6.8 Warning: what each control does to the SHIMMER

The shimmer is the part of this reverb that is better than the commercial units
it gets compared to, and it is the part most easily destroyed by a control
added for a different reason. The mechanism is in `fx_sh_tick` and the
crossfade at `t1 = t1 + fx_rv_muls(fx_sh_tick(c, t1) - t1, c->rv_shim)`: the
pitch shifter sits **inside the loop**, crossfading **one of the two
figure-of-eight taps** (`t1`, the `RV_DEL1` tail). Its loop gain is therefore
not `krt²` but `krt² x crossfade_loss x FM1_RV_SHMK` — measured at 0.858 and
1.14 respectively — and `FM1_RV_DSTR` records the consequence: SHIMMER gives
**3.5 dB of swing on the DECAY scan where the other rooms give 8.9**.

**The one rule.** The shimmer is a **per-lap** process: each trip round the
loop shifts the content up another octave, and what stops the climb is the
damping eating content that has left the band. **Anything that changes the
per-lap gain or the per-lap spectrum changes the shimmer.** To preserve it
exactly, five things must be held constant: `krt`, SHIMMER's fixed `rv_klp`
(`FM1_RV_KLPS`, 0.90), the tank allpass coefficient, the loop length, and
`FM1_RV_SHMK`.

| Control | Changes the shimmer? | What must be held, and why |
| --- | --- | --- |
| `MIX`, `PREDLY`, `ATTACK` | **No** | All outside the loop. Safe. |
| `DIFF-E` | **No, meaningfully** | The input diffusers are outside the loop; the shifted content never passes them again. Safe. |
| `DIFF-L` | **Yes, strongly** | The tank allpasses are what every generation of octave passes through on every lap. More late diffusion smears each octave's onset — that is the difference between *sheen* and *discrete octaves arriving*. The centre detent must reproduce today's `rv_kap` exactly for the SHIMMER room (the existing `fm1_rv_kap` already centres on the room's own figure; `DIFF-L` must keep that property) or the character moves the moment the control is added. |
| `DAMP` / `DAMPFRQ` | **Yes, and they are already special-cased** | SHIMMER **ignores the DAMP knob today** — `fx_chan_set_slot_q8` case 3 skips it and case 1 forces `FM1_RV_KLPS = 0.90`, deliberately brighter than it looks like it should be "because the damping is what EVENTUALLY stops the octaves climbing — too much of it and the shifted content is eaten after two passes and there is no shimmer, only a dull reverb." **Keep the special case.** When DAMP becomes a shelf, SHIMMER must take a fixed (corner, amount) pair equivalent to today's 0.90 one-pole and continue to ignore both knobs. Exposing DAMP in SHIMMER would hand the player a knob whose top half deletes the effect. |
| `BASSMUL` / `BASSFRQ` | **Yes, and it is the dangerous one** | The shimmer's loop gain is *already* lifted above `krt²` by `FM1_RV_SHMK`. At DECAY 127 the round trip is `0.96 x 0.858 x 1.14 = 0.939`; a bass multiplier of 1.5 on top of that is **1.41 — a runaway**, and the DC blocker caps 0 Hz only, not 60 Hz. The `FM1_RV_BASS` generator of §6.3 must take `FM1_RV_SHMK` and the crossfade loss into account for the SHIMMER room, or the clamp is computed for the wrong loop. **Recommendation: halve `BASSMUL`'s upward range in SHIMMER, or disable boost there entirely.** It is also the control the shimmer needs least — the effect ascends, and a knob that makes the *bottom* ring longer pulls against it. |
| `MODRATE` / `MODDEP` | **Yes: indirectly today, directly after gap 3** | LFO2 moves the `RV_DEL2` tap — the half the shifter is **not** in — so today the shifted path is modulated only by LFO1's input smear. Closing gap 3 by moving LFO1 into the tank would put modulation on the shifted path **for the first time**. Do it on `RV_D2A/B` (the half without the shifter) first and measure with T15 before touching the `del1` half. Separately: the shifter has its own warble at `FX_SH_INC`, one window per 2,048 samples = **10.77 Hz**. `MODRATE`'s range must stay well below it and must not reach a small-integer ratio of it, or the two beat and the sheen pulses. The 0.05–3.0 Hz range of §6.1 is chosen for that. |
| `SIZE` | **Yes, badly, and it also collides** | Two separate problems. (a) **Memory:** `FX_SH_B = 5062` sits immediately above where the plate's lines end, and SHIMMER *is* the plate geometry for exactly that reason. Any SIZE that scales the plate's lines **upward** walks into the shifter's buffer — the same class of fault as the AP1 smear that dropped a core. Scaling downward is safe. (b) **Character:** the octave-climb rate is laps per second, which is `fs / loop_length`. The plate's 8.7 laps/s *is* the rate at which the shimmer ascends, and that rate is the sound. **Clamp SIZE to ≤ 1.0x for SHIMMER**, and treat any change at all as a character change requiring a listen, not just a T15 run. |
| `HICUT` | **Yes, in the worst way** | It is outside the loop, so it cannot stop the octaves climbing — it only removes them **after** the tank has spent cycles making them. A player reaching for HICUT to tame a bright shimmer is paying for sheen and then throwing it away. **The shimmer's brightness is set with DAMP, inside the loop, where it also limits the climb.** The panel should leave HICUT neutral in every SHIMMER factory patch, and the manual should say why. |
| `LOCUT` | **No** | Outside the loop, below everything the shifter produces. Safe, and arguably useful — the shifter's crossfade is the one block in this tank that generates low-frequency content the input never had (§5.12), and T2 run on the SHIMMER room is the test for it. |

**The standing instruction.** Before any change to `fx_rv1`, `fx_sh_tick`,
`FM1_RV_SHMK`, `FM1_RV_KLPS`, the geometry tables or the diffusion
coefficients: run **T15**. It costs one impulse and ten seconds of comparison,
and it is the only thing standing between an incremental improvement to the
reverb and the loss of the one effect on this instrument that nobody wants
replaced.
