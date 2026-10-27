# The DSP blocks: how they are specified, measured and accepted

This directory exists because the instrument was built without it, and the
cost came due all at once.

Four faults shipped in a row that a written specification and a real
measurement would each have caught before a player did:

- A lowpass whose highest cutoff was 12.5 kHz, so "fully open" was still
  20 dB down at 16 kHz. The filter was correct. Nobody had written down
  that a fully open filter must be transparent.
- A reverb that lost 13 dB across its DECAY knob, because every input gain
  had been measured at one decay setting and nothing said the level had to
  hold across the others.
- A plate reverb compressing by 3.7 dB at long decay, which looked like a
  level and was a limiter.
- A decay coefficient taken from the ROOM number after ROOM stopped being
  the decay control, surviving only because nothing routed through it.

Every one of these passed the test suite. The tests asserted what the code
did, not what the effect is supposed to be.

So: **each DSP block gets a specification before it gets fixed.** The spec
says what the block IS, with numbers. The acceptance tests come from the
spec. The code is then judged against the spec, not the other way round.

## The measurement standard: saw waves

An ideal sawtooth has harmonic *n* at amplitude exactly 1/*n*. That one fact
is the whole method.

Feed a block a saw and measure each harmonic, and you have the block's
transfer function at forty-odd frequencies in a single pass, **against a
reference that is known exactly rather than measured**. No sweeping, no
windowing error, no reference recording to drift against. If harmonic 12
comes out 6 dB below 1/12, the block has 6 dB of loss at 12·f₀ and there is
nothing to argue about.

It is also the excitation that catches what single tones miss:

- **One sine cannot show intermodulation.** A single tone into a non-linear
  block produces harmonics, which are all *above* it. Two or more tones
  produce sum and difference products, and the differences land *below*.
  A saw is forty tones.
- **Total RMS of a low saw hides everything.** A 110 Hz saw keeps nearly all
  its energy in the first few harmonics, so its total RMS barely moves
  however the filter is set. A test built on that figure read +0.1 dB while
  the filter ate the top octave. Measure **per harmonic**, never total
  energy.

The source must be **additive** — a sum of sines, truncated below Nyquist —
so the input spectrum is exact and contains no aliasing to be mistaken for
the block's own behaviour.

`dsp/host/saw_probe.cc` implements this and is callable for any block.

### The rule that makes a measurement trustworthy

**A measurement tool must first be shown to measure a known-flat path
correctly.** Every probe here self-checks against a pass-through before it
reports anything. A tool that has not done that is not evidence.

## A specification that is not enforced is a wish

The first audit of this directory counted every acceptance criterion in
every specification here and asked one question of each: does something
FAIL if it is violated?

**14 enforced. 11 measured. 55 absent.**

"Measured" means a probe prints the number and nobody reads it. That is the
same standing as absent — a probe printed the plate's 3.7 dB of compression
for as long as the fault existed, and the fault shipped anyway.

Worse, of the fourteen enforced, several had been implemented at tolerances
three to six times looser than the specification they came from. The
reverb's level test was written at 3.0 dB, and 6.0 dB for the hall, against
a spec that says 1.0. The thirteen-decibel fault that caused this directory
to exist would have needed only to shrink to 2.9 dB to pass as green.

So three rules, which are the point of the whole exercise:

1. **An acceptance criterion is an assertion that fails the build.** If a
   human has to read a number for the test to mean anything, it means
   nothing. Probes are for investigating; the suite is for deciding.
2. **The tolerance in the test is the tolerance in the specification.** Not
   a rounder number, not the measured value plus a margin, not whatever
   makes it pass today. If the code cannot meet the spec, the test fails
   and that is the correct outcome — leave it failing and say so.
3. **A test that stops short of where the fault lives is not a test.** The
   open-filter check asserted transparency at 1 kHz, 8 kHz and 12.5 kHz. The
   bug was 20 dB of loss at 16 kHz. It passed every run.

## What a block's specification must contain

1. **The reference algorithm**, named and cited, with the actual difference
   equations and coefficients — not a description of them.
2. **Expected behaviour as testable claims with numbers.** "The passband
   gain is 1.0 at every cutoff" is a claim. "Sounds good" is not.
3. **The acceptance test**, concrete enough that someone else can implement
   it from the text alone: excitation, what to measure, tolerances,
   pass/fail.
4. **Known failure modes**, each written as *the symptom a player would
   report*. "DC accumulates in the tank" is for us; "rumble that builds up
   under a held note" is what arrives in a bug report, and the spec has to
   connect the two.
5. **Current implementation: known gaps** — where the code departs from the
   spec today. Writing the gap down is not fixing it, and is not meant to
   be.

## The bus carries ±8.0, not ±1.0

`FM1_FX_CEIL` is 8.0. A block that saturates, clamps or scales against Q15
is assuming ±1.0, and it will be wrong by 18 dB on a hot signal and right on
a quiet one — which is why this survives testing. It has now been found four
times:

- `fx_lphp1` clipped in-loop. Fixed once, and the lesson was not written
  down, so it recurred.
- The Haas widener soft-clips into an int16 line while the other channel
  passes 8.0 — up to 18 dB of L/R asymmetry, with distortion on one side
  only, invisible below 0.95 FS.
- Both waveshapers clamp to Q15 on the ±8.0 bus.
- `BITS` is referenced to Q15, so "2 bits" on the panel is 2 bits at unity
  and 5 bits at the ceiling. The crush depth depends on how hard you drive
  it, and nothing says so.

**Every new block states which scale it works in, and every test drives it
at the ceiling as well as at unity.** A test that only ever runs at −12 dBFS
cannot see this class of fault at all.

## A tolerance written after the measurement is not a tolerance

Three of them have now been found sitting exactly around the fault they were
named for:

- The reverb's level test at 3.0 dB, and 6.0 for the hall, against a spec of
  1.0. The 13 dB fault needed only to shrink to 2.9 dB to pass.
- `FX_WIDTH`'s identity check at "within 1 LSB", around an error that is
  exactly one LSB on half the samples.
- "CRUSH adds no DC" at ±2048 bus units, against a structural budget of 0.5
  — 128 times the claim it is named after.

None of these was dishonest. Each is what happens when the number is chosen
after looking at the measurement instead of taken from the specification.
That is what rule 2 above forbids, and this is the evidence for it.

## Identity requirements

Some properties are absolute and get stated as such, because they are cheap
to test and catastrophic to get wrong:

- **A dry path is an identity.** At 0% wet, out must equal in, sample for
  sample. Half-rate and block-rate implementations are the ones that break
  this, and the symptom is a loss of low end rather than an obvious fault.
- **A linear block cannot create energy below its input band.** Anything
  found under the fundamental was invented by non-linearity, wraparound or
  accumulated DC.
- **A filter opening up must never reduce total energy.** Every partial that
  was passing still passes, and more join it.

## Index

| Block | Specification | Acceptance tests |
|---|---|---|
| State-variable filter | [FILTER.md](FILTER.md) | saw per-harmonic response |
| Reverb | [REVERB.md](REVERB.md) | saw spectrum, impulse density, decay |
| Delay | [DELAY.md](DELAY.md) | saw on the comb peaks, tap position, per-lap decay |
| Granular sprayer | [GRANULAR.md](GRANULAR.md) | saw per-harmonic transposition, constant-input OLA |
| Chorus / flanger | [CHORUS.md](CHORUS.md) | saw per-harmonic comb against its closed form, constant-input identity |
| Bit crusher | [BITCRUSH.md](BITCRUSH.md) | saw per-harmonic against the Dirichlet envelope, named image bins, error RMS per bit depth |
| Channel EQ | [EQ.md](EQ.md) | saw per-harmonic against RBJ's closed form, bit-exact identity at 0 dB |
| Comb / resonator inserts | [COMB.md](COMB.md) | saw on the comb peaks and in the notches, cents across the tuning range, per-lap decay |
| Wavefolder and overdrive | [SATURATION.md](SATURATION.md) | saw harmonic expansion against its closed form, aliasing at non-harmonic bins |
| Stereo width, pan, Haas | [WIDTH.md](WIDTH.md) | saw per-harmonic on the **mono sum**, width identity, pan law sweep |

GRANULAR.md is the one specification here for a block that **does not exist
yet** — written first, for once, rather than after a player found the fault.
It has no "current implementation" section; in its place it maps the shimmer's
`fx_sh_tick`, which is already a frozen two-grain case of it, and states why
the shimmer must stay a separate code path.

DELAY.md specifies a block that exists with five of its sixteen controls, and
is the first here to cost every proposed control in cycles before any of them
is written — §3 is a ranked table with an implementation order and a list of
what does not fit.

CHORUS.md is the third of that kind and the most extreme case of it: the block
exists with **three** of its sixteen controls, and most of what separates a
chorus from a flanger, a vibrato and an ensemble is a constant in the source.

WIDTH.md is the first here to specify something that is not one block: `FX_WIDTH`,
the per-voice pan law and the global HAAS delay cannot be judged apart, because
the question a player asks is about all three at once — *what happens when this
is summed to mono?* It is organised around that one requirement, and it states
per technique what survives the sum and what cancels, with the frequencies.

SATURATION.md is the first here for a **non-linear** block, and the saw method
pays off twice over: the input spectrum is known exactly, so every output
component at a harmonic can be checked against the shaping function's closed
form, and every component that is **not** at a harmonic was created by
aliasing and by nothing else. §3 makes that separation a requirement on the
probe — `gcd(periods, win)` must be 1, or every alias lands on a harmonic bin
and the measurement reads zero from a block that is tearing the band apart.

BITCRUSH.md is the inverse of every other document here: its block's artefacts
**are** the effect, so the spec has to say which ones are wanted, at what
frequency and at what level, before it can say which ones are still faults. It
is the one place the README's "a linear block cannot create energy below its
input band" rule is suspended — and §3 enumerates, by name and by level, the
sub-fundamental bins a decimator is allowed to invent. It also adds a rule to
the saw method: the analysis window must contain a whole number of **hold**
periods as well as signal periods, or the images leak and the claim is
unmeasurable.

COMB.md is the first here whose subject is **pitch** rather than level or
spectrum, and it is organised around that: §2 is a whole section on tuning,
because `fs/f` is not an integer, and the cents cost of every way of rounding
it is the thing that decides whether the block works. It is also the first to
find the fault it was written to look for — a tuning path doing arithmetic the
unit cannot carry — still live in the code, in two places.

EQ.md is the one here whose subject block's **job is to do nothing**, and it is
organised around that: the identity at 0 dB is claimed bit-exactly rather than
in decibels, for every band type, because a 0.00 dB reading is consistent with
an LSB of error on every sample of every voice. It is also the first to settle
a "two filter cores" question by showing there is only one — and to record that
the seven comments still claiming otherwise are how a reader concludes there
are two.

Every block in the instrument now has a specification. The condition this
directory exists to end — blocks that are in the instrument and are not
written down — is ended; keeping it ended is the standing job.

## Licence

`dsp/` is MIT and stays GPL-free. `references/` holds GPL-3.0 firmwares:
read them for ideas, cite them by name, never copy code from them into
`dsp/` or into a document that feeds it. Published literature — Dattorro,
Simper, Zavalishin — is citable and its coefficient tables are fine to
state.
