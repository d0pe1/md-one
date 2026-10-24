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
the `FX_RV_*` / `FM1_RV_*` tables. **Recorded, not fixed.** Several of these
are deliberate and defensible; what matters is that they are now written down
and testable rather than implicit.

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

5. **The level compensation uses `sqrt(1-krt²)` where the topology implies
   `sqrt(1-krt⁴)`.** `FM1_RV_DCOMP` is documented as
   `sqrt(1-krt²)/sqrt(1-krt(100)²)`, but a signal passes the `krt` scalar
   twice per lap in the figure of eight (`acc = apout + t2·krt` in one half,
   `apout + t1·krt` in the other), so the round-trip gain is `krt²` and the
   correct law is `sqrt(1 - krt⁴)` (§2.3). The difference is 2.9 dB of
   over-correction at DECAY 127. It is worth testing whether the per-room
   `FM1_RV_DSTR` fractions (4096 / 3200 / 0 / 1800) are measuring room
   physics or are absorbing this modelling error — the shape of the HALL
   result (needs *none* of the correction) is what you would expect if the
   correction were simply the wrong curve.

6. **DECAY claims no time.** `fm1_rv_krt` maps the knob to `0.33 … 0.98` by a
   squared curve. There is no published knob → RT60 table, so T4 cannot be run
   as specified. Worse, the arithmetic does not obviously agree with the
   probe: the HALL loop is 7,657 samples at 22.05 kHz = 347 ms, so at
   `krt = 0.98` with DAMP at 0 the round-trip loss is 0.35 dB and §1.6 gives
   **RT60 ≈ 59 s**, far longer than anything the probe has reported. Either
   something else is dominating the decay (quantisation in `fx_rv_pack`? the
   `klp` floor? the probe's own threshold?) or the measurement method differs
   from T4's. **Nobody currently knows which, and that is the point of this
   document.** Settle it with T4 before touching any coefficient.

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
