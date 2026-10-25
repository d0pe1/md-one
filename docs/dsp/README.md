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

Blocks not yet specified: wavefolder, overdrive, bitcrusher,
width, EQ, the comb and resonator inserts. They are in the instrument and
they are not yet written down, which is exactly the condition this directory
exists to end.

## Licence

`dsp/` is MIT and stays GPL-free. `references/` holds GPL-3.0 firmwares:
read them for ideas, cite them by name, never copy code from them into
`dsp/` or into a document that feeds it. Published literature — Dattorro,
Simper, Zavalishin — is citable and its coefficient tables are fine to
state.
