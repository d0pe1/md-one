# Measured cost

Every number here was **measured**, and the ones that matter were measured on
the device rather than in the emulator. The distinction is not pedantry: the
emulator is a reliable model of the logic and a **1.92x optimistic** model of
the timing, so an effect that fits comfortably there can still miss the block
deadline on real silicon.

Where a DSP document under `docs/dsp/` quotes a cycle count, this is the file
it is quoting. It was extracted from the project's working notes when those
were retired, because the numbers are cited and the narrative around them was
not.

**How to re-take any of it.** `GLO -> BENCH` applies a fixed configuration to
the running engine and reads `fm1_ticks()`, so the figure includes everything
that preempts the audio ISR. From a host, `scripts/bench-pipeline.py` rebuilds
the same configuration as a patch and loads it over the bridge, which is
repeatable and keeps a hand off the knobs inside a max-hold window.

---

## Per-effect cost

**CPU**, measured one voice / triple saw / same build, as the cost of
switching one rack channel on:

| rack | cycles/block | % budget (emu) | ≈ device |
|---|---|---|---|
| `FX_NONE` | 117,082 | — | — |
| `FX_WIDTH` | 131,854 | 1.06% | 2.1% |
| `FX_CRUSH` | 132,009 | 1.07% | 2.1% |
| `FX_DELAY` | 159,231 | 3.31% | **6.6%** |
| the three reverbs, at half rate | ~51,100 | ~3.7% | **~7.3%** |

DELAY was 5.3% and is 6.6% since it learned to stage its rate: at the full
rate it pays the phase counter and the output interpolation for nothing,
because there every input sample is already a line step. Recovering it means
hoisting the delay's state into locals for the block path, the way `FX_LP`
already does — a duplicate of the effect's hottest loop, for 1.3 points,
against the 21 the second core just freed. Left alone deliberately.

The reverbs were 22–25% of the device before the network went to half rate.
They are priced from the four-parallel table below rather than one at a
time, because one at a time is not what anybody patches.

About 13,200 of every row is channel plumbing each effect pays regardless.

**MEASURED ON THE DEVICE**, which is the only authority — GLO → BENCH
applies fixed configurations to the running engine and reads `fm1_ticks()`,
so these include everything that preempts the audio ISR:

| BENCH, three voices | device peak |
|---|---|
| `3V +CHAIN` (both filters @24 dB, both slots, 3 EQ, drive) | **75%** |
| `3V +4FX` (the above + reverb, delay, chorus, lowpass) | **96%** |
| `3V +4FX`, **two cores**, voices split 2/1 | **~75%** |

So the worst case anyone can build fits, with four points to spare, and the
four effect channels cost 21 of it. Nothing played by accident is that
heavy on every axis at once.

> **EVERY ROW ABOVE IS A PEAK, AND A PEAK IS A MAX-HOLD.** It keeps the
> highest block since the last clear, so one transient sticks to it for ever
> — including the transient of *setting the measurement up*. Turning
> ALGORITHM to load a bench configuration rebuilds the patch, and that
> rebuild lands in the number the rebuild was meant to measure.
>
> Measured on `FM-1_971` over the bridge, `3V +4FX` bench patch loaded,
> three voices sounding, **nothing touched for eight seconds**:
>
> | | ticks | of budget |
> |---|---|---|
> | last block | 84,215 | 60.4% |
> | peak | 84,486 | **60.6%** |
>
> **Peak and steady 0.2 points apart, 0 late in 4,207 blocks.** The audio
> path is flat. Reading telemetry over SysEx 6.7 times a second does not
> move it either — the peak stayed 60.6%. Clearing after the configuration
> is applied is still the rule: **clear, then measure**, or a rebuild's
> transient is in the number the rebuild was meant to take.

> ### THE 60% ROW IS A TWO-VOICE FIGURE. ⚠️
>
> **"Three voices sounding" was not three voices sounding.** The 60.4% above
> and the 91% the owner reads under 16th notes are the same engine with a
> different number of voices *awake*, and the gap is almost entirely the
> third one.
>
> `Drone::RenderVoiceRange` skips a voice outright when `fm1_env_idle()` —
> level zero and not attacking. The patch on `FM-1_971` sustains voice 1 at
> **zero** with a 2.4 s decay, so between notes that voice is silent and
> skipped, and the only thing a note does is wake it up. The bench loader
> sets LEVEL, DEST, SHAPE and the chain but **not SUSTAIN**, so loading
> `3V +4FX` does not change this.
>
> Measured on `FM-1_971` over the bridge, same patch, same `3V +4FX` chain
> built over MIDI, `last` sampled four times a second through each window so
> a sustained cost separates from a transient:
>
> | | held | 16ths at 145 BPM | delta |
> |---|---|---|---|
> | voice SUSTAIN as the patch has it (voice 1 asleep) | 60.4% | 91.2% | **+30.8** |
> | every voice SUSTAIN 127 — **the engine's own default** | 83.4% | 87.7% | **+4.3** |
> | bare voices, SUSTAIN as the patch has it | 15.6% | 29.7% | +14.1 |
> | bare voices, SUSTAIN 127 | 22.1% | 26.3% | **+4.2** |
>
> With nothing asleep the dense-note cost is **4.3 points**, and it is the
> *same number* bare and with the full rack — so what is left is a prologue
> cost, not anything in the voice or FX path. Three controls close the other
> readings off: note-ons on a channel no voice listens to cost **nothing**
> (so it is not USB, the ring or `midi_service`), note-*offs* cost nothing,
> and striking at a fixed pitch and a fixed velocity costs exactly as much
> as a walking melody (so it is not `ApplyPitch`, not the cascade, and not
> `MD_SRC_KEY` / `MD_SRC_VEL`, neither of which is implicated at all).
>
> So the honest reading of the table above is **~91% for three sounding
> voices of `3V +4FX`**, and 60% for two of them. There is no 30-point
> control-path transient; there was a sleeping voice.
>
> A real transient does exist and is much smaller — a type change, including
> `fx_chan_clear_line`'s 32 KiB scrub, moved the peak ~3.6 points and an
> ordinary parameter write ~0.1.

**The matrix costs about 0.7 of a point on top of that**, measured rather
than assumed — `probe_drone.cc` takes `-DMOD_SLOTS_ON=n` and the heavy
config above was run at 0 and at 32:

| 3 voices, heavy config | emu cycles/block |
|---|---|
| matrix empty (a new patch) | 756,817 |
| all 32 slots routed, mixed targets and curves | 761,677 |

4,860 cycles, 0.35% of the emulator's budget and ~0.7% of the device's. An
EMPTY matrix is 2,368 cycles **cheaper** than the per-voice block it
replaced: that one called `ModOf` twice at several sites to decide whether
it wanted the answer, and each call was a table lookup.

**The four modulation envelopes were not free, and an empty matrix did not
make them so.** `G_EN*_SUS` defaults to 127 and `G_EN*_TRIG` to FREE, so all
four are gated open at `Init` and sustain for ever, and the prologue
advanced each of them 256 times a block to re-assign a constant that nothing
need be reading. `probe_drone.cc` takes `-DMENV_ON=n` and prices them:

| 3 voices, TRIPLE SAW, no rack | emu cycles/block |
|---|---|
| per-sample tick loop (what shipped) | 260,956 |
| `fm1_env_block`, the stage short-circuit | 243,761 |

**17,195 cycles a block, 1.23% of the emulator's budget**, and it was 43% of
the engine's *entire fixed per-block overhead* (39,672 → 22,476 with the
per-voice cost taken out). On the device the same quantity reads larger:
switching two envelopes between asleep and awake-at-sustain moved the meter
**2.9 points**, so four is ~5.8.

> **THE SAVING ONLY APPLIES TO AN ENVELOPE THAT IS RUNNING.** The tick loop
> was already guarded by
> `if (fm1_env_idle(e) && !menv_loop_[n]) { menv_out_[n] = 0; continue; }`,
> so an *idle* modulation envelope cost nothing before this change either.
> What `fm1_env_block` removes is the 256 ticks spent by an envelope sitting
> in SUSTAIN or HOLD — a state the defaults walk straight into, since
> `G_EN*_SUS` is 127 and `G_EN*_TRIG` is FREE.
>
> Measured after flashing the fix, which is how this qualifier was found:
> `envsleep.py`'s three rows — EN3/EN4 awake, all four awake, all four asleep
> — now read **12.2% held in all three**, where the same rows differed before.
> But `awake.py`'s `3V +4FX` row read **83.4% held both before and after**,
> because that configuration leaves the modulation envelopes idle and they
> were already being skipped.
>
> So quote the 5.8 as a ceiling for four sustaining envelopes, not as a
> number any patch collects. A patch whose envelopes are idle gains nothing,
> and that is not a regression — it is a cost it never paid.

Bit-identical output —
`dsp/tests/test_env.cc` holds the block form against the tick loop sample
for sample across every stage, both curves, both modes and block sizes that
divide nothing, and a deliberately wrong HOLD short-circuit fails 7 of its
12 assertions.

Every emulator figure in the rest of this document was taken with the tick
loop and so is ~17,200 cycles high for three voices.

So the real ceiling is about **96.7%** and the margin is three points, not
four.

Device against emulator here is 75 / 39.5 = **1.90×**, which is the
cycles-per-instruction story and not a mystery — see the clock section
below.

**The table below prices ONE channel at a time**, which is not what anybody
patches; `probe_drone.cc` takes `-DFX_PARALLEL=1` with `RACK1..RACK4` for
the realistic shape:

| four voices, plus… | cycles/block | emu | ≈ device |
|---|---|---|---|
| nothing | 347,188 | 24.9% | **49.8%** |
| 4 × WIDTH | 400,057 | 28.7% | 57.4% |
| HALL + DELAY + CHORUS + LP | 558,498 | 40.1% | **80.2%** |
| 4 × HALL | 551,618 | 39.6% | **79.2%** |

The last two were 88.7% and 139.7% at full rate — four reverbs were
impossible and now fit. A reverb channel is about **51,100 cycles, 7.3% of
the device**, down from 22%.

That is on the probe's MINIMAL voice chain (F2 off, EQ off, one slot).
With F1 and the comb slot on, four voices are 412,202 rather than 347,188,
so a realistic patch reads about 17 points higher: two reverbs ≈ 74%,
three ≈ 81%, four ≈ 88%. `FM1_RV_MAX` is 2 on that basis; 3 would be
defensible.

Three things follow, and they are the whole brief:

1. **The voices alone are most of the device.** Three with the full chain
   are 75% before one effect is switched on. Braids is only about a
   quarter of a voice; the rest is our filters, slots, EQ, drive, drift,
   envelope, pan and mix. A 6-op FM voice is ~60 instructions a sample
   against our ~665, which is why other firmwares fit more: FM makes
   timbre from arithmetic, subtractive makes it from filters.
2. **The reverb is the only discretionary item big enough to matter.** Four
   of them is 40% OVER budget. Everything else on the rack is rounding
   error beside it.
3. **A channel costs ~13,200 cycles before its effect runs** — the `fxin_`
   clear, the dry/wet blend, the deposit pass.

The third row is the owner's own 92% patch, and the harness reproduces it
to within 3%, so this model can be trusted to choose between fixes.

**What is NOT worth doing:** reducing `FM1_NODE_OUTS` from 4 to 2. The
cable loop runs once per BLOCK per node and an unplugged cable hits
`continue` on the first compare, so the change would save about eight
compares a block. The cost is per cable actually PLUGGED (a 512-sample
multiply-add-clamp pass), and that is already pay-for-what-you-use.

**Done: the reverb runs at half rate**, and the rack now refuses to load
more reverbs than it can run (`FM1_RV_MAX` in `fm1_rack.h`, enforced by
`fx_rack_set_type`, which is the only way a type should be set). The three
reverb types are the last entries in the list, so a channel that cannot
have one simply stops at DELAY on ALGORITHM — no hole in the middle to
navigate.

It saves CPU and only CPU. It does **not** free pool: the channel line is
shared with the delay, which needs all 16,384 samples for its 371 ms at
full rate, so the reverb leaves the top half unused.


---

## The second core

### Splitting the voices across both cores: 96% -> 75%

`2 CORES  V2/1  C1 C1000002`, and **`3V +4FX` reads ~75% where it read 96%**.
Two voices on core 0, one on core 1, the rack and everything after the join
still on core 0.

| `3V +4FX`, device peak | |
|---|---|
| single core | 96% |
| voice split, 2/1 | **~75%** |

**The overhead is about 2 points, not 3.** One voice is ~23 points and 21
of them came back, so the join and the contention together cost ~2 --
cheaper than the idle-spin figure below, and for a reason worth keeping:
a core spinning on the mailbox issues a `csync` per iteration against a
shared cache, while a core doing real work issues useful memory traffic.
**Budget ~2 points per hand-over, not 3**, when modelling the next one.

### Pipelining the rack onto core 1: 84% -> 58%, for 5.804 ms of latency

**The rack is pipelined onto core 1, behind a switch, OFF at every boot.**
SHIFT + ALGORITHM on GLO/BENCH throws it; `fm1_bridge.py bench --pipe
on|off` throws it from a host. The BENCH cores line gains `PIPE` (asked for
and live) or `PIPE?` (asked for and fell back).

**First, a correction to the row above.** `3V +4FX` does not read 75% on
the device, it reads **84%**. The 75 was measured through the BENCH page,
which cannot be driven from a host, so it was never re-taken after the
reverb types collapsed into one. Every figure below comes from
`scripts/bench-pipeline.py`, which rebuilds `drone_bench_apply(BM_MAX)` as a
PATCH and loads it over the bridge -- same configuration, same base patch,
repeatable from a script, and no hand on a knob inside a max-hold window.

| `3V +4FX`, split 2/1, device peak | |
|---|---|
| rack on core 0 (the shipped default) | **84.3%** |
| rack pipelined onto core 1 | **58.3%** |
| 3 voices with the rack unplugged, for reference | 55.6% |

**26 points, and the rack is 28.4 of the 84.** The two independent
measurements agree to within two points, which is the join, the banking and
the extra buffer traffic. 0 late blocks and 0 UAC missed in both.

**WHAT IT COSTS IS ONE BLOCK OF LATENCY: 5.804 ms, on everything.**

The rack eats what the voices produce. There is nothing for it to read
until they have finished, so it cannot run BESIDE them on the same block --
the only way it ever runs in parallel is for it to process the PREVIOUS
one. That is not an implementation detail that could be optimised away; it
is the dependency.

And it lands on a path that had **one** block of committed buffering and
now has two. `platform.c`'s `abuf` is the only stage between `Render` and
the codec, so Render-to-pin goes from 5.8-11.6 ms (mean 8.7) to 11.6-17.4
(mean 14.5). Over USB the ring adds 80-128 frames on top of that either
way. **The instrument's output latency roughly doubles.** That is the
whole of the trade and it is a listening decision, which is why it is a
switch and why it is off.

**The delay is UNIFORM, and that was the other real design choice.** A
cheaper version delays only the FX return: 8 KiB instead of 18, no
ping-pong on the bus or the mix buses. It was rejected. A voice sent both
straight to OUT and through an insert would then have its two copies
5.8 ms apart, which is a comb filter with notches every 172 Hz -- a tone
change, not a latency change, and one that would arrive silently. The
shipped form holds the dry path back with the wet one, so the whole output
is simply later.

**The design that was rejected for taking too little.** The rack's four
channels are independent in the block path, so they can be split two and
two across the cores AFTER the join -- no latency at all. It prices out at
about 7 points rather than 26: the voice stage still has an unavoidable
barrier at 2 voices, the second hand-over costs another ~2, and it only
works when no cable points at another FX channel (a forward FX-to-FX cable
is a serial dependency the per-sample path exists to honour). Worth
knowing about if the 5.8 ms is ever judged unacceptable; it is the
no-latency fallback position, not a replacement.

**A backward cable is unchanged.** `fx_rack_has_feedback` and the
per-sample interleave both moved into `Drone::RackBlock` verbatim, so the
decision is still made from `rack_`, about the block being processed, on
whichever core runs it. A backward cable still buys one SAMPLE of feedback,
not one block. `test_split` asserts it on its own patch rather than
assuming it follows from the forward case.

**A LOST JOB CAN NO LONGER BE BIT-IDENTICAL, and that is honest rather
than hidden.** A voice job clears what it fills, so taking it back is free
and exact -- `fm1_par.h`'s "safe to run twice". The rack is not: it is
128 KiB of delay line, eight reverb cursors and six filter states being
read, modified and written, and a channel run again has advanced its line
twice. So the worker raises a flag the moment it finishes the rack and
core 0 only takes it back if that flag is down. If the worker dies
half-way through the rack, one block has some channels processed twice --
one glitch, once, then the worker is held and everything after is
single-core. That is exactly what `fm1_par.h` already promises ("one
glitch and then one core, never silence").

`dsp/tests/test_split.cc` states the new contract instead of weakening the
old one:

| mode | what is asserted |
|---|---|
| no worker / REFUSE | **no delay at all** and byte-identical -- a unit that cannot pipeline must not pay 5.8 ms for the privilege |
| INLINE / THREAD / CHAOS | byte-identical to the single-core render **delayed by exactly one block**, first block silent |
| backward cable, THREAD | the same, on a feedback patch |
| LOSE | every block before the lost one exact; not silent; and **the same loss twice gives the same bytes twice** |

Proven red first: with `SetPipeline` stubbed out, five of those fail.
Clean under ThreadSanitizer.

**Cost in RAM: 18 KiB** (`bus_`, `fxin_` and `mixin_` each ping-pong).
`.pool` goes 294,644 -> 313,604 of 344,064, so ~30 KiB is still free. Three
epochs are live inside one block -- this core's voices and the worker's
voices of block N, and the joined block N-1 the rack is chewing on -- and
ping-pong rather than a copy because copying 18 KiB a block would cost
about a point of what the move is buying.

**Direct evidence the rack really executes over there**, since a rack that
silently did nothing would read as the same saving: with every voice
muted and the four channels still plugged, `core 1 wait` goes from 0.000 ms
to **1.363 ms** -- 23.5% of a block, which is the rack's measured cost.
Core 0 ran out of work and stood waiting for it.

### An idle core 1 costs 3 points

Step 1 is built and flashed (`hal/fm1_cpu1.{h,S}`, borrowed from Felucca
1.6.1).

**Core 1 is running — INFERRED, not yet read off the screen.** The BENCH
line that states it (`2 CORES  C1 C1000002`) has not been reported back.
What has been measured is the cost below, and a core that failed to start
cannot produce it: `fm1_cpu1_start()` holds it after a 20 ms timeout, and
a held core costs nothing. Only a running one spins. Confirm the line
anyway — "it must be running because it is expensive" is exactly the kind
of reasoning this document's rule 4 exists to distrust.

It produced the first real number, by regressing:

| `3V +4FX`, device peak | |
|---|---|
| core 1 held | **96%** |
| core 1 started, given NOTHING to do | **99%**, audible artefacts |

Its wait loop reads the mailbox with a `csync` every iteration at full
clock, and the cores share the caches. **A spinning core 1 is not idle in
any sense that matters to the one doing the work.**

> **THE POLARITY IN THIS PARAGRAPH IS STALE AND WAS REVERTED.** It once
> read "off unless FX is held at power-on". The shipped behaviour is the
> opposite and `platform.c:511` says why: the split is the feature, so it
> is ON by default, and **FX held at power-on is the ESCAPE HATCH** that
> keeps the second core down. The window opens before the screen does, so
> anyone pressing FX when they see something has already missed it.

**That 3 points is a floor on the overhead the split has to beat**, and it
makes the "96 → ~50" projection above too optimistic. Note also that
`fm1_cpu1_wait()` spins the same way, so during the join BOTH cores are
burning cache bandwidth — which is an argument for a BALANCED split, where
neither waits long, rather than merely a large one.

**And it retired the other suspect, which is the good news.** `.c1_text`
inserted 160 bytes in front of `.fast_text`, moving the whole audio path.
`.fast_text` is ~40 KB against a 32 KB I-cache, so it does not fit and
which lines collide depends on where it starts — a few points were
plausible. A normal boot came back at exactly 96%. **The audio path's cost
is not sitting on a cache-alignment accident**, so RAMTEXT can be changed
without re-measuring everything.
