# Recurring bug families

Each of these has bitten **more than once** in this codebase. They are listed
because the second occurrence of a bug is a failure of memory, not of skill,
and a list is cheaper than the memory.

Most are consequences of how the engine is written rather than of the chip:
fixed point throughout, where a shift stands in for a divide and a byte stands
in for a continuous control. That is a choice — the FPU is real and measures
2.84 cycles an op against 1.77 for an integer ALU op — made so the host tests
can compare bit-for-bit with the device. The last two families are not about
the target at all; they are about trusting a test.

1. **`>>` on a negative value floors, it does not divide.** Six instances so far:
   detune, comb tuning, resonator tuning, envelope decay, the fine-detune Q8
   rewrite, slot tuning. Round symmetrically about zero for anything bipolar.
2. **A control with high internal resolution whose consumer reads the byte.**
   Fine editing only exists where the engine reads the **Q8 accumulator**
   (`acc[]` / `gacc_[]`). Adding a name to `HasFine` without doing that work
   ships a gesture with no effect. **Test the effect, never the list.**
3. **A knob whose travel collapses to a few values.** `span = 2048 >> (rate >> 4)`
   gave DRIFT eight speeds across 128 positions; GLIDE had the same fault
   earlier. Suspect every shift-based mapping.
4. **A parameter mirrored as a literal in `fm1_drone_c.h`.** Inserting mid-enum
   renumbers everything after. The `static_assert` block catches it — let it.
   Append at the end when unsure.
5. **C++ designated initialisers must follow declaration order.** Moving an enum
   entry without moving its `FM1_PDEF` row fails with an unhelpful message.
6. **A field added to `Drone` without initialising it in `Init()`.** `.pool` is
   zeroed at boot so the device hides it; only a host test with a *local* `Drone`
   finds it. ASan caught `scope_w_` this way.
7. **Ids collide between the voice and global tables.** `G_EN(0,G_EN_REL)` is 71
   and so is `P_SL(0,P_SL_P2)`. Any lookup keyed on a parameter id **must check
   scope first** — this shipped a modulation envelope's RELEASE knob labelled
   `FEEDBK`.
8. **The test can be wrong instead of the engine.** Two cables measured 1.79×
   (the limiter, working); the LFO sine measured 2.5% error (the test sampling a
   block early). Check the harness before believing a failure. The delay's
   headroom case was the same: it asserted a figure I had never computed,
   and the engine was doing exactly what the design said.
9. **A full suite of passing tests can miss the only property that
   matters.** The first reverb made a tail, honoured DECAY and DAMP,
   decorrelated its sides, stayed bounded and agreed across both code
   paths — seven assertions, all green — and sounded like "a broken chirpy
   resonator mess". Nothing measured ECHO DENSITY. When an effect is
   reported as sounding wrong while the tests are green, the tests are
   measuring the wrong axis; find the axis before touching the code.
   `make -C dsp verb` and the crest-factor case in `test_verb` are that
   axis for the reverb. **Before writing a DSP block, go and read how the
   references do it** — `references/eurorack/` is MIT and is the same
   source Braids comes from.
10. **Anything inside a feedback loop pays its rounding error once per pass.**
   Outside a loop a half-LSB is a half-LSB. Inside one it is multiplied by
   `1/(1-g)`, and every choice is wrong in a different direction: a floor is
   DC, round-to-nearest **amplifies** sub-LSB values into a limit cycle
   (measured: a reverb impulse that got *louder*), and truncation toward zero
   is an energy sink that eats the tail. The reverb went through all three
   before the answer turned out to be "stop quantising" — read the `32de9aa`
   commit before re-deriving it.
11. **A filter inside a feedback loop is not a tone control.** The player
    hears its per-pass attenuation, not its corner. The reverb's damper at a
    12.5 kHz corner — the top of the instrument's tuning table, which should
    sound like nothing at all — removed 4.2 dB of broadband energy *per
    pass*, 24 times a second, and turned a 20-second tail into a 4-second
    one. Its "off" position has to be a literal coefficient of 1.0.
12. **A `max` or a bound written as a literal beside a growing name table.**
    The per-voice matrix declared `max 5` for its SOURCE while
    `MD_SRC_COUNT` was 11, so VCA and all four modulation envelopes were
    implemented, named, documented as sources — and unselectable on every
    page, for as long as they existed. The same literal 5 was in `ui_fmt`,
    so even a slot set over MIDI displayed as `---`. Three copies, none
    wrong when written. **Nobody ever looks at a maximum**, so bound it by
    the count (`MD_SRC_COUNT - 1`) and assert it: `test_matrix` in
    `test_pages.c` is what that looks like.
13. **A counter that runs off the end of its type instead of its array.**
    `fm1_ccmap_build` guarded `cc < 128` on the WRITE and let its `next`
    counter keep incrementing — correct while there were 127 globals <!-- doc-check: history -->, and a
    wrap to 0 at 255. The bounds check was on the right variable in the
    wrong place. Prefer `int` for anything that counts past an array.
14. **A value DERIVED from the descriptor and cached, while the descriptor
    itself is live.** `Layout::build` resolved `Widget::automatic` into a
    concrete knob-or-drop-down once, when the editor's tabs were built, and
    stored the answer in `Group::widgets`. Everything else about an FX slot —
    its name, its inert flag, its label set, its value set — was re-read from
    the directory on every rebuild and was always right; the one *derived*
    value was not, so each slot kept the widget the **first-seen effect**
    gave it. A REVERB ROOM drop-down stayed a drop-down over DELAY TIME,
    filled from an entry that no longer had labels: an empty box with no unit,
    sitting among correctly-renamed neighbours that had visibly re-packed
    around it. The whole dynamic-descriptor machinery worked. One cached
    *conclusion* about it did not. **Ask of every cached value: what did I
    derive this from, and can that thing change?** Prefer re-deriving at the
    point of use when the answer is yes and the derivation is a function call.
    * **And the other end of the same cache: a digest that did not cover what
      it claimed to.** A host may cache the whole descriptor for the life of
      the REVISION, which is a CRC over the descriptor walk taken with the
      patch-dependent parts skipped. `br_desc_eset` skipped on
      `br_digging && flags` — but `BR_EF_BANDED` is a flag, so a banded set's
      member *names* never entered the revision, and renaming one changed the
      firmware without moving it. `total` was digested, so adding or removing
      a band was caught; only renames were invisible. The comment directly
      above the line already said banded sets are "safe in the digest with
      its members", and `br_desc_vset` 120 lines below already tested
      `flags & BR_VF_DYNAMIC` rather than bare `flags`. **When a cache has an
      invalidation signal, the question is not whether the signal works but
      exactly which changes it covers** — and the answer should be written as
      a mask, not as "is it flagged at all".
15. **Two names that were distinct collapse into one when a second vendored
    tree arrives.** Both of these landed within an hour of each other when
    Plaits was added beside Braids, and neither error named its cause.
    * **Object files, by stem.** `firmware/tools/build.py`,
      `dsp/target/check.sh` and `scripts/measure-drone-cycles.sh` all built
      `build/<stem>.o`. `braids/resources.cc` and `plaits/resources.cc` are
      different files with the same stem, so the second silently overwrote
      the first *and* the link list named it twice. Whether that produced a
      missing-symbol error or a quietly wrong binary depended on
      `--gc-sections`. All three now use `<parent>_<stem>.o`. **If a source
      list can hold two paths with the same basename, the basename is not an
      identifier.**
    * **Preprocessor macros, by include order.** `dsp/target/probe_drone.cc`
      had `#ifndef SLOPE / #define SLOPE FP_12` as a build knob.
      `stmlib/dsp/dsp.h` defines a *function-like* `SLOPE(out, in, pos, neg)`,
      and it entered that probe's include graph the moment the engine grew a
      Plaits oscillator. MI's definition came first, the `#ifndef` suppressed
      ours, and the two bare uses expanded to a function-like macro name with
      no arguments — which the preprocessor leaves alone. The compiler said
      "use of undeclared identifier 'SLOPE'", which names the symbol and
      nothing else. **A short ALL-CAPS name in our own code is a collision
      waiting for the next vendored header.** Renamed to `VSLOPE`, which
      `probe_change.cc` had been using all along.

## Things that are true and easy to doubt

- **The LFOs are global**, shared by all voices. DRIFT is per-voice — that is the
  difference between them, and it is deliberate.
- **The VCA envelope must stay per-voice and per-sample.** The four modulation
  envelopes run per-sample but feed block-rate modulation, so their effective
  resolution is 5.8 ms. A half-millisecond click is the VCA's job.
- **The patch is not written on a timer.** A flash erase is ~50 ms with
  interrupts off and a drone never goes quiet, so the old idle autosave was a
  guaranteed dropout. It now writes on SHIFT+PATCH or when every voice is muted,
  and the header shows `*` while unsaved.
- **Never quote `PATCH_MAGIC` from memory.** It lives in
  `firmware/firmware/src/drone.c` and nowhere else is authoritative. This line
  used to name the value, and was wrong twice: it said `0xDB` long after that
  stopped being true, then `0xEA` <!-- doc-check: history --> for the same
  reason. The gate's `docs` stage
  now derives it. It has been bumped three times in one session before now —
  bump it whenever a stored byte changes meaning, and write the migration in
  the same session.
