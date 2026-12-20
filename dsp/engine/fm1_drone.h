/* SPDX-License-Identifier: MIT
 *
 * The drone engine: four always-on voices, each a Braids macro oscillator
 * through a tuned comb, with slow independent drift, mixed to stereo.
 *
 * Shaped by what the measurements said (docs/BRAIDS_PORT.md):
 *
 *   - four voices is 12.9% of the audio budget at the most expensive shape,
 *     and 68.6 KiB of the 390 KiB of RAM available, so neither is a limit;
 *   - every voice keeps the full MacroOscillator, so any of the 48 shapes can
 *     play on any voice;
 *   - no reverb: the output goes to a DAW over USB audio where space is free
 *     and better. The pool buys tuned combs instead.
 *
 * Everything here is integer, so the host tests compare bit-for-bit with the
 * device. The chip's FPU is real, but this build does not emit float ops and
 * has no soft-float, so a single float fails the link. dsp/target/check.sh
 * enforces that.
 */
#ifndef FM1_DRONE_H
#define FM1_DRONE_H

#include "../mi/fm1_braids.h"
#include "../mi/fm1_plaits.h"
#include "fm1_shapes.h"              /* FM1_SHAPE_PLAITS: where Braids ends */
#include "../shared/fm1_fixed.h"
#include "fm1_drift.h"
#include "fm1_env.h"
#include "fm1_eq.h"
#include "fm1_filter.h"
#include "fm1_slot.h"
#include "fm1_params.h"
#include "fm1_lfo.h"
#include "fm1_rack.h"
#include "../shared/fm1_clock.h"

/* THREE, not four.
 *
 * Four voices with the full chain -- both filters at 24 dB, both insert
 * slots, three EQ bands, drive -- measured 96% of the device with no
 * effect loaded at all, and 116% with a rack. The fourth voice was the
 * one that did not fit.
 *
 * It is a cheap loss and that is the owner's argument, not a
 * rationalisation: Braids already has chord and multi-oscillator shapes,
 * so one voice carries what two of a plainer oscillator would, and three
 * of them is a bed with room to move. A fourth identical voice bought
 * density that TRIPLE_SAW or a chord shape gives away for nothing.
 *
 * What it buys back is about 170,000 cycles a block -- roughly 23 points
 * of the device -- plus 17,152 B of .pool per voice removed.
 *
 * Everything downstream derives from this: the patch layout, the MIDI
 * voice channels, SPREAD's fan, the envelope and LFO trigger lists. The
 * one thing it does NOT touch is the four MIXER channels or the four FX
 * channels, which were never per-voice. */
#define FM1_VOICES 3
#define FM1_BLOCK  256      /* the firmware's audio ISR block */

/* --- THE MAIN LOOP / AUDIO ISR SEAM ---------------------------------------
 *
 * The audio interrupt (fm1_alnk0_irq in firmware/src/platform.c) preempts the
 * main loop on the SAME CORE: core 1 is a worker that is started and waited
 * for from inside the render, never a second writer. So the only reordering
 * that can happen across this seam is the COMPILER's -- there is no store
 * buffer a core can hide a write from itself in, and an interrupt entry is a
 * hardware ordering point for everything the core has already retired.
 *
 * A compiler barrier is therefore exactly and only what is needed, which is
 * the same conclusion platform.c reached for its USB rings; this is the same
 * macro under a name that says which seam it guards. Spelled out rather than
 * shared because dsp/ is MIT and may not include the firmware tree.
 *
 * NOT a no-op fallback on an unknown compiler: a barrier that silently is
 * not one turns a correctness argument into a guess, on the audio path. */
#if defined(__GNUC__) || defined(__clang__)
#define FM1_PUBLISH() __asm__ volatile("" ::: "memory")
#else
#error "fm1_drone.h: FM1_PUBLISH needs a compiler barrier for this compiler"
#endif

namespace fm1 {

#define FM1_FILTERS 2       /* per voice: OSC -> F1 -> VCA -> F2 -> pan */

struct DroneVoice {
    /* TWO OSCILLATORS, ONE SOUNDING. Shapes 0..47 are Braids, 48 onwards are
     * Plaits (dsp/engine/fm1_shapes.h draws the line at FM1_SHAPE_PLAITS), and
     * every voice carries both so that any shape can play on any voice --
     * which has been this engine's rule since the Braids port, and is what
     * makes SHIFT + ALGORITHM safe to spin.
     *
     * The cost of the idle one is RAM, not time: nothing renders for a shape
     * that is not selected. BraidsVoice is 17,152 B of MacroOscillator,
     * almost all of it physical-model delay lines; PlaitsStringVoice is about
     * 5.4 KB, of which 5,120 B is String's own two delay lines. Measured, not
     * estimated -- firmware/tools/build.py prints the pool figure on every
     * build and refuses the link if it stops fitting.
     *
     * Use the Osc* methods below rather than reaching for either member.
     * They are the only place the two families are told apart, and they read
     * p[P_SHAPE] at each call rather than caching a flag beside it: a value
     * derived from a live descriptor and then cached is the bug that left the
     * FX tab showing the wrong units. */
    BraidsVoice       osc;
    PlaitsStringVoice pls;
    fm1_filter_t f[FM1_FILTERS];
    /* Two insert slots, between the filters. This is where COMB and RESO
     * went when they stopped being filter modes -- stackable now, and each
     * carries the delay line the filter gave up. */
    fm1_slot_t   sl[FM1_SLOTS];
    fm1_eq_t     eq;            /* three multimode bands, after F2 */
    int32_t      drive_q12;     /* Q12_ONE = clean, bypasses the saturator */
    fm1_drift_t  drift;
    fm1_env_t    env;           /* the VCA; `gate` below is its input */

    /* Three arrays, because a slewed parameter has three different answers
     * to "what is it".
     *
     *   p    what the RENDERER reads -- the value in force this block. Every
     *        read site in Render() already used this name, so slewing changed
     *        none of them.
     *   tgt  where it is heading: what was last set by a knob, a CC or a
     *        patch. GetParam returns this, so the screen shows what you asked
     *        for rather than a number crawling toward it.
     *   acc  the same value in Q8. Needed because p is a byte: a slew of one
     *        step per block would stall forever without somewhere to keep the
     *        fraction.
     *
     * tgt IS Q8 TOO, which is what makes fine editing possible at all.
     *
     * Braids takes its two parameters as 0..32767, and this engine has always
     * carried that precision in `acc` -- then thrown it away, because tgt was
     * a byte and every block truncated back to one. A knob could name 128
     * destinations while an LFO reaching the SAME destination ran at full
     * width: one parameter, two resolutions, depending on what moved it.
     *
     * These are ENCODERS, not pots -- unlimited travel -- so 128 was never a
     * physical limit, only a storage one. With tgt in Q8 a coarse click is
     * +-256 and a fine click is +-1, and the existing slew carries both
     * without a line of it changing.
     *
     * p stays a byte deliberately. It is what the CC map, the patch format
     * and the screen all speak, and widening it would cost all three to buy
     * resolution an enum or a filter-table index cannot use. */
    uint8_t      p[NPARAM];
    int16_t      tgt[NPARAM];   /* Q8, as acc */
    int16_t      acc[NPARAM];   /* Q8; 127 << 8 = 32512, inside int16 */
    int16_t      note;          /* MIDI note, 0..127 */
    /* THE VELOCITY OF THE NOTE THAT IS SOUNDING, 0..127, written by the
     * drain and read by nothing but ModSrc. Held, not slewed: it is a
     * property of the note, so it changes when the note does and at no other
     * time. `note` above is already exactly this for the key tracking -- VEL
     * only needs a field because, unlike the note, velocity had nowhere to
     * live at all. */
    uint8_t      vel;
    int16_t      pitch_base;    /* note+octave+detune+spread, before drift */
    /* Where the pitch actually IS, which during a glide is behind
     * pitch_base. Separate because the comb tunes from the base and must not
     * slide with the portamento -- a resonator chasing the note is a
     * different instrument from one the note slides against. */
    int32_t      pitch_now;
    /* THE GLIDE AS A SEGMENT, which is what a fixed TIME needs and a speed
     * does not. A constant rate needs no memory at all -- step toward the
     * target and stop when you arrive -- but then the arrival time is the
     * interval divided by the rate, and the knob cannot say how long
     * anything takes. A segment remembers where it set out from, where it
     * is going, and how far through it is.
     *
     * `inc` is Q31 of the whole move per sample, so `phase` reaches 1<<31 at
     * the end: one 32-bit divide when a note starts, a multiply-add per
     * block, and no division on the audio path at all. 1<<31 rather than
     * 1<<15 because a seven-second glide is 308,700 samples and a Q15
     * increment would round to zero and stall.
     *
     * `skip` is SLIDE's whole implementation: the note path sets it when a
     * note arrives that must NOT glide -- one played from silence -- and the
     * segment it starts is instant. Nothing else in the engine knows what
     * mode the voice is in. */
    int32_t      glide_from;
    int32_t      glide_to;
    uint32_t     glide_phase;
    uint32_t     glide_inc;
    uint8_t      glide_skip;
    int32_t      drift_now;     /* this block's drift, Q15, for the matrix */
    /* This voice's Braids noise stream, swapped into stmlib::Random around
     * its render. Per voice so three noisy voices are three noises, and so
     * that a voice sounds the same whichever core renders it. */
    uint32_t     rng;

    /* THE NOTE'S RANDOM. A SEPARATE STREAM FROM `rng` ABOVE, and that is the
     * point of its existing at all: `rng` is swapped into stmlib::Random
     * around this voice's render, so it IS Braids' noise. Drawing a
     * modulation value out of it would shift the oscillator's noise sequence
     * -- a patch would change timbre because somebody filled in a matrix row.
     * So the modulation random gets its own word, seeded apart from both the
     * noise and the drift, and nothing but the note drain touches it.
     *
     * Stepped TWICE per note-on, once for each of the two sources, so RNDQ
     * is an independent draw rather than a staircase of RND. Unconditionally
     * -- whether or not anything is routed -- so the sequence a seed gives
     * is a property of the firmware and not of the patchbay. */
    uint32_t     nrng;
    /* What those two draws produced, Q15 bipolar, held until the next note.
     * Written in the drain and read by ModSrc; no accumulator, no rate and
     * no slew, exactly like `vel` and `note` above. */
    int16_t      nrnd;          /* continuous, -32767..32767 */
    int16_t      nrndq;         /* MD_RNDQ_LEVELS steps, zero in the middle */

    uint8_t      gate;          /* sounding at all */

    /* HOW MANY NOTES THIS VOICE HAS BEEN STRUCK, wrapping freely.
     *
     * The gate above is a LEVEL and cannot answer "was there a note just
     * now". In DRONE mode -- the default, and the instrument's own idea of
     * itself -- a note latches and the gate never falls, so every note
     * after the first is invisible to anything watching for an edge. The
     * VCA envelope never noticed because NoteOn re-gates it
     * unconditionally; the four modulation envelopes, which are shared and
     * so cannot be re-gated from inside a voice's note, did.
     *
     * A COUNTER rather than a flag, because the reader runs once a block
     * and a flag would have to be cleared by someone -- and whoever cleared
     * it would decide which of four modulation envelopes got to see it.
     * Each reader keeps its own copy of what it last saw and compares, so
     * any number of them observe the same note independently, and a note
     * arriving twice within one block is still one restart rather than a
     * lost one. uint8_t wraps after 256 notes, which is harmless: the test
     * is inequality, never ordering. */
    uint8_t      strikes;

    /* --- THE AUDIO-RATE HALF OF A NOTE, WAITING FOR ITS SAMPLE -----------
     *
     * A note event has two halves and they belong at different rates.
     *
     * The CONTROL half -- pitch, velocity, the gate level, the strike
     * counter, the note's random draws -- is read by the block prologue:
     * ModBlock, the modulation envelopes and the LFO retriggers all run
     * once a block, before any voice, and they must see a note on exactly
     * the block it is applied to. That half still lands in the prologue,
     * unchanged, in queue order.
     *
     * The AUDIO half is the envelope gate and the oscillator strike -- the
     * two things that decide WHEN the note is heard. Those are deferred to
     * the sample the player actually hit, and this is where they wait:
     * one entry is (offset << 3) | action, action being the NA_* bits in
     * fm1_drone.cc.
     *
     * PER VOICE, not one shared list, and that is what makes the second
     * core safe: a voice job touches no state outside [lo, hi), so the
     * events it applies have to live inside the voice like everything else
     * it reads. A shared cursor would be a write race on every note.
     *
     * FOUR, and what happens at five. Four note events to ONE voice inside
     * 5.8 ms is 690 notes a second on a single voice; the owner's "full
     * sixteenths at 145" is 0.06 events a block across all three. If a
     * fifth arrives the OLDEST is applied immediately -- at offset 0, in
     * the prologue, which is exactly where every event landed before this
     * existed. So the degradation is monotone (never worse than the old
     * behaviour), it never drops an event, and it never reorders one: the
     * entries still pending all have offsets at or after the one that was
     * forced out. */
#define FM1_NEV 4
    uint16_t     ev[FM1_NEV];
    uint8_t      nev;

    /* WHAT THE MATRIX IS DELIVERING TO THIS VOICE, Q15 bipolar, one entry
     * per MD_* destination. Rewritten once a block by ModBlock().
     *
     * This is the half of the matrix rewrite that costs nothing. The old
     * per-voice block was PULLED: every use site asked ModOf to look up a
     * source and a depth and multiply them, and ModOf was called twice at
     * some sites because the answer was needed to decide whether to want it.
     * Thirty-two global slots cannot be pulled -- a use site would have to
     * scan all thirty-two to find the ones aimed at it.
     *
     * So it is PUSHED: thirty-two slots are evaluated once, into here, and a
     * use site reads one array entry. The matrix got four times bigger and
     * the per-destination cost went DOWN. */
    int16_t      mod[MD_NDEST];

    int16_t      scratch[FM1_BLOCK];

    /* --- the oscillator facade --------------------------------------------
     *
     * The six things the engine asks of an oscillator, dispatched on the
     * shape. Every call site used to read `d.osc.`; they read `d.Osc` now,
     * and this is the only code that knows there is more than one family.
     *
     * READ FROM p[P_SHAPE], NEVER FROM A CACHED FLAG. A `bool is_plaits`
     * beside it would be a value derived from state that is itself live, and
     * the FX tab has already demonstrated what that costs: the widgets were
     * resolved once when the tab was built and then kept while the descriptor
     * underneath them changed, so the controls moved and the units did not.
     * A byte comparison per call is cheaper than the class of bug.
     *
     * Not virtual, and the two oscillators share no base class. A vtable
     * would put an indirect call on the per-sample path for a choice that
     * changes when a knob turns; the branch predictor sees the same answer
     * every block. It also keeps both types concrete, so the pool accounting
     * in firmware/tools/build.py still has a size it can check. */
    inline bool OscIsPlaits() const { return p[P_SHAPE] >= FM1_SHAPE_PLAITS; }

    inline void OscInit()
    {
        /* BOTH, unconditionally. Init is not on any audio path, and an
         * oscillator that is initialised only when first selected is one that
         * renders from uninitialised delay lines the first time a patch loads
         * with it already chosen. */
        osc.Init();
        pls.Init();
    }

    inline void OscSetShape(uint8_t shape)
    {
        /* The Braids object is told the shape even when a Plaits one is
         * selected, so that going back is instant and silent. Plaits has
         * nothing to be told: its shape IS which object we call. */
        if (shape < FM1_SHAPE_PLAITS)
            osc.set_shape((braids::MacroOscillatorShape)shape);
    }

    inline void OscSetPitch(int16_t pitch)
    {
        if (OscIsPlaits()) pls.set_pitch(pitch);
        else               osc.set_pitch(pitch);
    }

    inline void OscSetParams(int16_t timbre, int16_t colour)
    {
        if (OscIsPlaits()) pls.set_parameters(timbre, colour);
        else               osc.set_parameters(timbre, colour);
    }

    /* STRUCT, the third oscillator control, which only the Plaits shapes
     * have. Braids' MacroOscillator takes two parameters and there is
     * nothing to hand it, so the Braids branch is not an omission.
     *
     * Separate from OscSetParams rather than a third argument to it,
     * because the two are read from different places: TIMBRE and COLOR come
     * out of the slewed Q8 accumulators with modulation summed in, and
     * STRUCT is read straight from the byte. Widening OscSetParams would
     * have made the Braids call site carry an argument it discards. */
    inline void OscSetStruct(int16_t structure)
    {
        if (OscIsPlaits()) pls.set_structure(structure);
    }

    inline void OscStrike()
    {
        if (OscIsPlaits()) {
            /* Velocity reaches the oscillator here and nowhere else. On a
             * string it is not a level: Plaits' accent lifts brightness and
             * damping as well as the excitation, so a soft note is darker and
             * shorter as well as quieter. Braids has no equivalent input --
             * its shapes take a bare Strike() -- which is why this is inside
             * the branch rather than above it. */
            pls.set_accent(vel);
            pls.Strike();
        } else {
            osc.Strike();
        }
    }

    inline void OscRender(int16_t *out, size_t n)
    {
        if (OscIsPlaits()) pls.Render(out, n);
        else               osc.Render(out, n);
    }
};

class Drone {
 public:
    void Init(uint32_t seed = 0x51F0A7u);

    /* --- control, from the main loop ----------------------------------- */

    /* ALL FOUR OF THESE ONLY ENQUEUE. See the PENDING NOTE EVENTS block
     * below: the apply happens at the top of the next Render, inside the
     * audio interrupt, and nothing here writes a structure the renderer
     * reads. The visible consequence is that a note takes effect ONE BLOCK
     * after it was enqueued -- 5.805 ms -- rather than at the instant the
     * main loop asked for it.
     *
     * ONE BLOCK, NOT "UP TO" ONE BLOCK, and the difference is the whole of
     * dsp/shared/fm1_clock.h. Each of these takes a `stamp` -- the bound
     * clock's tick when the event was RECEIVED -- and the drain turns it
     * into a sample offset inside the block it lands in, so a note played
     * 37% of the way through one block is heard 37% of the way through the
     * next. The delay is a constant and constants are inaudible; it was the
     * VARIANCE that sounded loose.
     *
     * `stamp` defaults to 0, which means "take the bound clock now". That
     * is right for anything enqueued the moment it happened -- a panel key,
     * a patch load, a bridge frame. A source whose receipt is earlier than
     * its enqueue -- USB MIDI arrives in the 10 kHz poll and is handed over
     * by the main loop, which may be repainting a screen -- passes the tick
     * it was really received at. With NO CLOCK BOUND every stamp is zero,
     * every offset is zero, and these behave exactly as they did before
     * sub-block timing existed. That is the degradation a source that
     * cannot be stamped gets: offset 0, and no invented position. */

    /* MIDI note on: sets pitch, strikes, opens the gate. 14 of Braids' shapes
     * are silent without the strike. */
    /* `vel` DEFAULTS, and only here. The C entry point fm1_drone_note_on --
     * the one the firmware uses, and the only path a played note takes --
     * requires it, so nothing that can carry a real velocity is allowed to
     * drop it. The default exists for the fifty-odd host rigs and probes
     * that play a note to make a sound and have no opinion about how hard:
     * making each of them say `100` would be fifty edits that assert
     * nothing. 100 is what drone.c transmits for its own keys, so "an
     * internal strike" is one velocity everywhere. */
    void NoteOn(uint8_t voice, uint8_t note, uint8_t vel = 100,
                uint32_t stamp = 0);
    void NoteOff(uint8_t voice, uint32_t stamp = 0);

    /* Silence or restore a voice WITHOUT re-striking it. NoteOn re-excites the
     * shape, which is wrong for mute/solo: un-soloing a bowed voice should
     * return it as it was, not re-bow it.
     *
     * The "only on an edge" test that used to live here moved into the
     * drain, where the gate it has to compare against now lives. It is the
     * same test against the same byte; see ApplyNote. */
    void SetGate(uint8_t voice, uint8_t on, uint32_t stamp = 0);

    /* HOW MANY NOTE EVENTS WERE REFUSED BECAUSE THE QUEUE WAS FULL.
     *
     * Structurally zero: FM1_NQ is sized above the worst burst that can
     * reach the engine between two drains (the arithmetic is below). It is
     * reported for the same reason usb.c reports midi_drop_cnt -- a non-zero
     * value does not mean the instrument is busy, it means a producer was
     * added without the sizing being redone. */
    uint16_t NoteDrops() const { return nq_drop_; }

    /* How many voices this core renders itself; the rest go to the worker.
     * FM1_VOICES (the default) hands nothing over. Takes effect on the next
     * block -- it is read once per block and changing it mid-render would
     * split one block two ways. */
    void SetSplit(uint8_t voices_here)
    { split_ = voices_here <= FM1_VOICES ? voices_here : FM1_VOICES; }
    uint8_t Split() const { return split_; }

    /* PIPELINE THE FX RACK ONTO THE WORKER -- AND ADD ONE BLOCK OF LATENCY.
     *
     * The rack consumes what the voices produce, so it cannot run beside
     * them on the same block: there is nothing for it to read until they
     * have finished. The only way it ever runs in PARALLEL with a voice is
     * for it to process the PREVIOUS block, which is what this does.
     *
     * That costs exactly one block, 5.804 ms at 44.1 kHz, and it is UNIFORM
     * -- the dry path is delayed with the wet one, because the whole of a
     * block's output is held back, not just the part that went through an
     * effect. A skewed version (FX late, dry on time) would be cheaper in
     * RAM and much worse to listen to: a voice sent both straight to OUT and
     * through an insert would comb-filter at 172 Hz.
     *
     * Off by default. The instrument goes to a DAW and 5.8 ms is a feel
     * decision, not an engineering one -- see docs/MEASUREMENTS.md. With the
     * worker unbound or the split disabled this flag does nothing at all:
     * the rack runs where it always ran, on this core, on this block.
     *
     * Takes effect on the next block. Switching it either way drops the
     * block in flight, so it is a gesture to make between notes. */
    void SetPipeline(uint8_t on);
    uint8_t Pipelined() const { return pipe_on_; }

    /* Did the last block actually pipeline? Pipelined() is what was ASKED
     * for; this is what happened, which differs whenever the worker is
     * absent, the split is off, or core 1 has been held after a lost job. */
    uint8_t PipeLive() const { return pipe_live_; }

    /* Re-excite without changing pitch -- a re-bow rather than a new note. */
    void Strike(uint8_t voice, uint32_t stamp = 0);

    /* Set a per-voice parameter (index from fm1_params.h, value 0..max). */
    void SetParam(uint8_t voice, uint8_t param, uint8_t value);
    void SetGlobal(fm1_gidx_t param, uint8_t value);

    /* THE TEMPO, in frames per quarter note, Q8. 0 means no clock.
     *
     * Straight from fm1_transport_fpq_q8. Cheap enough to call on every
     * MIDI clock pulse and meant to be -- it walks four channels and
     * compares -- and harmless to call with 0, which is what an instrument
     * with nothing plugged into it reports for ever.
     *
     * NOT A PARAMETER, deliberately. The tempo is not the patch's to
     * remember: a set saved at 120 and reopened at 140 must take the new
     * tempo, and a stored BPM would fight the clock for the first bar. The
     * SUBDIVISION is in the patch, as FX slot 5, and that is the part that
     * belongs to the sound. */
    void SetTempo(uint32_t fpq_q8)
    {
        lfo_fpq_q8_ = fpq_q8;
        fx_rack_set_tempo(&rack_, fpq_q8);
        /* AND EVERY SYNCED LFO. No threshold here, unlike the delay: an
         * LFO has no buffer to jump through, so re-deriving the increment
         * on a slightly different estimate moves its SPEED by a fraction
         * of a percent and never its PHASE. There is nothing to click, so
         * there is nothing to debounce -- and tracking the tempo exactly
         * is the whole point of the control. */
        for (uint8_t n = 0; n < FM1_LFOS; n++) {
            if (!lfo_[n].sync) continue;
            uint32_t inc = fm1_lfo_sync_inc(fpq_q8, lfo_[n].sync);
            if (inc) fm1_lfo_set_inc(&lfo_[n], inc);
        }
    }

    /* Nudge a parameter by `delta` SIXTEENTH-BIT steps -- the fine gesture.
     *
     * 256 of these make one coarse step, so one click here is 1/32768 of the
     * range rather than 1/128. It is the only way to reach the resolution
     * Braids actually takes: VOWEL blends across a 12-bit field and gets 16
     * of its 4096 values from a coarse knob.
     *
     * `snap` is the coarse gesture instead: it rounds to the 128-grid IN THE
     * DIRECTION OF TRAVEL first, so a coarse click after a fine edit always
     * both moves and lands on the grid -- which is what keeps exact centre
     * reachable, and on a bipolar control centre is what OFF means.
     *
     * Returns the new coarse value, for the screen. */
    uint8_t NudgeParam(uint8_t voice, uint8_t param, int32_t delta, int snap);
    uint8_t NudgeGlobal(fm1_gidx_t param, int32_t delta, int snap);

    /* Does this parameter carry more than its coarse byte to the engine?
     * Only where the extra bits reach something -- offering precision that
     * changes nothing is the same lie as a mislabelled knob. */
    static int HasFine(uint8_t param);
    /* The same question for a GLOBAL. Fine editing was voice-only, which
     * left the effect rack's cutoff -- a trapezoidal filter, interpolated,
     * with exactly the argument the voice cutoffs have -- stuck on whole
     * knob steps because it happens to live in the other table. */
    static int HasFineGlobal(fm1_gidx_t param);
    uint8_t GetFineGlobal(fm1_gidx_t param) const;

    /* The fractional part of a target, 0..255, and a way to put it back.
     * The patch saves these: without them a fine edit survives until the
     * next power cycle and then quietly vanishes, which is the same silent
     * loss the patch magic exists to prevent. */
    uint8_t GetFine(uint8_t voice, uint8_t param) const;
    void    SetFine(uint8_t voice, uint8_t param, uint8_t frac);

    uint8_t GetParam(uint8_t voice, uint8_t param) const;

    /* Pitch in 1/128 semitone to Hz in Q16, interpolated within the semitone.
     *
     * What the comb and the resonators tune from. Public and static because
     * it used to quantise to whole semitones, which made the slots jump an
     * entire semitone the moment detune went one cent flat -- audible as the
     * harmonics changing instrument at the centre detent, and invisible to
     * every test that only looked at the pitch. */
    static q16_t PitchToHz(int32_t pitch);

    /* The voice's pitch before drift, in 1/128 semitone -- note, octave,
     * detune and spread, exactly as it reaches the oscillator.
     *
     * Exposed so tuning can be TESTED rather than listened for. The detune
     * knob was asymmetric about its own centre for a while, by one pitch
     * unit, which is inaudible as a pitch and unmistakable as a step when you
     * cross zero. Nothing could see it: the parameter read back correctly,
     * the sound was the only evidence, and the sound is not a unit test. */
    int16_t PitchBase(uint8_t voice) const
    { return voice < FM1_VOICES ? v_[voice].pitch_base : 0; }

    /* The UI has to SHOW a global, not only set one. Without this the FX and
     * GLO pages could edit values they could not display. */
    uint8_t GetGlobal(fm1_gidx_t param) const;

    /* Post-fader peak for the mixer meter, 0..127, with a slow fall.
     *
     * Post-fader because the meter has one job -- showing what the channel
     * actually contributes -- and a channel pulled down must read quiet or it
     * is lying about the balance. Taken after F2 and before pan, so panning a
     * voice moves it without changing what its meter says.
     *
     * Peak rather than RMS, falling about 130 dB/s: a drone that sits
     * steadily hot and one that peaks once look identical on a fast meter,
     * and on this instrument nearly everything is the first kind. */
    uint8_t Meter(uint8_t voice) const
    { return voice < FM1_VOICES ? meter_[voice] : 0; }

    /* The mix buses have their own meters: a bus is where several voices land,
     * so a voice meter cannot tell you whether the SUM is too hot. */
    uint8_t MixMeter(uint8_t ch) const
    { return ch < FM1_MIX_CHANS ? mixmeter_[ch] : 0; }

    uint8_t SumMeter() const { return summeter_; }

    /* Oldest-first, so the caller draws left to right without knowing where
     * the write head is. */
    uint8_t Scope(uint8_t i) const
    { return scope_[(uint8_t)((scope_w_ + i) % FM1_SCOPE_POINTS)]; }

    /* Did this channel reach full scale recently? The meter turns entirely
     * red when it did.
     *
     * Held for ~0.5 s rather than reported instantaneously: a clip lasting
     * one block is 5.8 ms, which no eye catches, and an overload you cannot
     * see is the same as one that did not happen. */
    bool Clipping(uint8_t voice) const
    { return voice < FM1_VOICES && clip_[voice] != 0; }

    /* --- audio, from the ISR -------------------------------------------- */

    /* n stereo frames, interleaved L R L R. ADDS to out, as app_audio() does,
     * so the buffer must be zeroed or carry something to mix into. */
    void Render(int16_t *out, uint32_t n);

    /* An LFO's output right now, Q15 bipolar and already scaled by AMOUNT.
     * The LFO page draws it moving: a modulator you cannot see is one you
     * have to guess at, and at 0.1 Hz guessing takes ten seconds a go. */
    /* For the column meters on the modulator pages. */
    q15_t EnvValue(uint8_t n) const
    { return n < FM1_MOD_ENVS ? menv_out_[n] : 0; }

    uint8_t ModEnvStage(uint8_t n) const
    { return n < FM1_MOD_ENVS ? menv_[n].stage : (uint8_t)ENV_IDLE; }

    /* AN EFFECT CHANNEL AS THE DSP IS ACTUALLY HOLDING IT, read only.
     *
     * GetGlobal returns the TARGET -- what the player asked for -- which is
     * exactly what a modulated parameter is not. The matrix pushes its sum
     * into the channel through a setter every block, and until this existed
     * there was no way to ask which slot the push LANDED on: every test of
     * a global modulation had to infer it from the audio, which cannot
     * distinguish "moved the wrong parameter" from "moved the right one by
     * the wrong amount".
     *
     * That blind spot is what let ModPushGlobals read one slot and write a
     * different one for as long as it did. test_fx_target_slots in
     * dsp/tests/test_mix.cc is the assertion it was missing. */
    const fx_chan_t &FxChan(uint8_t n) const
    { return rack_.ch[n < FM1_FX_CHANS ? n : 0]; }

    /* A VOICE AS THE DSP IS ACTUALLY HOLDING IT, read only -- the same window
     * FxChan opens on an effect channel, and for the same reason.
     *
     * GetParam returns the TARGET: what the player asked for. A modulated
     * parameter is precisely what that is not, and the voice destinations
     * that cost a setter -- the cutoffs, the resonances, the slots -- land
     * inside f[] and sl[] where nothing outside could see them. Without this
     * every test of a voice modulation has to infer which parameter moved
     * from the audio, and audio cannot tell "moved the wrong one" apart from
     * "moved the right one by the wrong amount". That blind spot is what let
     * an FX row read one slot and write another for as long as it did, one
     * level up; this is the voice-level answer to it.
     *
     * test_voice_dest_reach in dsp/tests/test_mix.cc is what it is for. */
    const DroneVoice &VoiceState(uint8_t n) const
    { return v_[n < FM1_VOICES ? n : 0]; }

    /* DIRT on every voice filter, 0..127, 0 = the filter that shipped.
     *
     * A STEPPING STONE, AND SAID SO. The real home for this is a parameter
     * -- it belongs beside CUT and RES, per voice, per filter, saved in the
     * patch -- and that costs a patch-format migration, which this repo has
     * tooling for and which is not worth spending before somebody has heard
     * the thing. Until then this is how the host renderer and the probes
     * reach it, and it sets every voice alike.
     *
     * NOT ON THE 6 dB SLOPE. That path runs fm1_tpt1_t, a one-pole with no
     * resonance and so nothing to lean on the ceiling; dirt there would be a
     * waveshaper rather than a filter character. 12 and 24 dB only. */
    void SetFilterDirt(int amount)
    {
        for (uint8_t v = 0; v < FM1_VOICES; v++)
            for (uint8_t i = 0; i < FM1_FILTERS; i++) {
                fm1_tpt_set_dirt(&v_[v].f[i].t1, amount);
                fm1_tpt_set_dirt(&v_[v].f[i].t2, amount);
            }
    }

    q15_t LfoValue(uint8_t n) const
    { return n < FM1_LFOS ? lfo_out_[n] : 0; }

    /* What matrix slot n is delivering, Q15 bipolar -- source, curve and
     * amount, exactly as ModBlock computes them. For the MATRIX page's live
     * bars. Voice 1's drift and envelope for a per-voice source, which is
     * the same answer the page can show in one bar for a row that may be
     * feeding three voices different amounts. */
    q15_t ModValue(uint8_t slot) const;

    /* WHAT A SOURCE IS PUTTING OUT RIGHT NOW, before any slot's curve or
     * amount -- which is the whole difference between this and ModValue.
     *
     * ModValue answers "what is slot 7 delivering", and a host drawing one
     * ring per matrix ROW would want that. This answers "where is LFO2",
     * and a host that already knows the matrix -- the plugin walks it --
     * derives every ring from a handful of these instead of one reading
     * per row. Eleven numbers against thirty-two, on a wire where the
     * telemetry frame is the thing being paid for.
     *
     * `vi` is the voice and matters only to the per-voice sources: the VCA
     * envelope, DRIFT, VEL, KEY and the note randoms. The four LFOs and
     * the four modulation envelopes are global and ignore it. */
    q15_t SrcValue(uint8_t src, uint8_t vi) const
    {
        return (q15_t)ModSrc(src, vi < FM1_VOICES ? vi : (uint8_t)0u);
    }

    /* Which envelope segment a voice is in, ENV_* from fm1_env.h. The ENV
     * page marks it on the curve: on a drone machine the envelope is often
     * minutes long, so "where am I" is a real question rather than a
     * decoration. */
    uint8_t EnvStage(uint8_t voice) const
    { return voice < FM1_VOICES ? v_[voice].env.stage : (uint8_t)ENV_IDLE; }

    /* The value actually IN FORCE this block, which during a slew is behind
     * the target. Not what the screen should show -- that is GetParam -- but
     * a test cannot otherwise see whether a slew arrived, and "it stalled one
     * step short" is exactly the failure worth catching. */
    uint8_t CurrentParam(uint8_t voice, uint8_t param) const
    { return (voice < FM1_VOICES && param < NPARAM) ? v_[voice].p[param] : 0; }

    /* The same window on a GLOBAL: the value in force, not the target.
     *
     * The difference is the whole question for anything enum-valued -- an
     * LFO's POLARITY that is slewed reads NEG from GetGlobal the instant it
     * is set and spends 45 ms actually inverted through POS. Only this can
     * tell those apart, which is why the TRIG and POL walk went unnoticed. */
    uint8_t CurrentGlobal(fm1_gidx_t param) const
    { return param < NGPARAM ? g_[param] : 0; }

    /* Land every slewed parameter on its target at once.
     *
     * A patch load is not a knob turn: restoring 42 parameters and then
     * hearing them slide into place over 45 ms is a glitch, not a feature.
     * Call this after setting many parameters at once. */
    void SnapParams();

 private:
    void ApplyPitch(uint8_t v);

    /* --- PENDING NOTE EVENTS: how a note reaches the engine --------------
     *
     * The same seam as the PENDING APPLIES below, and the same fault: NoteOn,
     * NoteOff, SetGate and Strike wrote `gate`, `note`, `pitch_now`, the VCA
     * envelope, the oscillator's pitch and strike flag, and -- through
     * ApplyPitch -- both filters' key and both slots' key and comb delay,
     * ALL FROM THE MAIN LOOP, with the audio interrupt free to land on any
     * instruction of it. A comb whose delay moves half way through a block
     * is a single-sample step, and this one fires ON EVERY NOTE, which is
     * why dense playing crackles where a knob turn only clicks.
     *
     * A QUEUE, NOT A BITMASK, and the difference is the whole design.
     *
     * A parameter change is "index i moved, go and look": the value is
     * already in tgt[] and setting the bit twice is setting it once, so a
     * bitmask coalesces for free and cannot overflow. A NOTE CARRIES ITS
     * OWN DATA -- which voice, what pitch, gate up or down -- and two notes
     * to the same voice inside one block are TWO EVENTS, not one. Coalescing
     * them would drop a strike, which is exactly the retrigger the strikes
     * counter was added to preserve. So the events are queued, in order, and
     * applied in order.
     *
     * ONE ENTRY IS ONE WORD: kind in bits 12..10, voice in 9..7, note or
     * gate in 6..0, VELOCITY in 19..13, and the ARRIVAL STAMP in 31..20.
     * Still a single aligned store -- the producer never publishes a
     * half-written event, whatever the interrupt does.
     *
     * THE STAMP TOOK THE TWELVE BITS THAT WERE LEFT, which is the whole
     * reason sub-block timing cost no memory and no second store. It is the
     * bound clock's tick shifted right by FM1_STAMP_SHIFT; the drain
     * subtracts the previous block's start stamp and converts the
     * difference to a frame index. See dsp/shared/fm1_clock.h for the
     * arithmetic and what it resolves to -- a quarter of a frame, against
     * an arrival time the 10 kHz USB poll only knows to 4.4 frames.
     *
     * A parallel array of full 32-bit stamps would have been 4 KiB of .bss
     * and, worse, a SECOND STORE to publish one event. The ordering
     * argument at the bottom of this block rests on the entry being one
     * word; twelve bits that were already there keeps it that way.
     *
     * IT WAS A HALFWORD, and velocity is why it is not. Thirteen bits left
     * three spare and a velocity is seven, so the choices were to widen the
     * entry or to carry velocity in a parallel byte array beside it. The
     * parallel array is 1 KiB cheaper (1024 halfwords + 1024 bytes against
     * 1024 words) and gives up the property the paragraph above is about:
     * two stores to publish one event, so the single-store atomicity becomes
     * an ordering argument about a second array. With 82 KiB of the 96 KiB
     * RAM region free, 2 KiB is not worth an invariant. Note-off, gate and
     * strike entries carry a zero velocity they never read; a dead field in
     * three of four kinds is cheaper than a kind-dependent layout.
     *
     * NOTHING ABOUT THE SIZING MOVED, because the sizing is in ENTRIES and
     * the entry COUNT is unchanged -- see the re-derivation below, which is
     * the same 608 against the same FM1_NQ of 1024. What changed is 2 KiB of
     * .bss, from FM1_NQ * 2 to FM1_NQ * 4.
     *
     * HOW BIG, AND WHY OVERFLOW IS UNREACHABLE RATHER THAN HANDLED. The
     * same shape of argument usb.c's EP1_ROOM makes for a dropped packet:
     *
     *   - a USB frame is 1 ms and carries at most one 64-byte EP1 OUT
     *     packet, which is 16 USB-MIDI events (usb.c, ep1_take);
     *   - a block is 256 frames at 44.1 kHz = 5.805 ms, and at most
     *     ceil(5.805) = 6 frame starts fall inside a window that long, so
     *     at most 6 x 16 = 96 events ARRIVE between two drains;
     *   - the ring may already be holding events when the window opens.
     *     EP1_ROOM refuses a packet unless 24 of the 64 slots are free, so
     *     the fill after the largest accepted packet is at most 40 + 16 =
     *     56, and midi_service drains the whole ring in one pass -- so all
     *     56 can reach the engine inside the same window;
     *   - 96 + 56 = 152 MIDI messages per drain interval;
     *   - each of those costs at most one note call plus one apply_gates(),
     *     and apply_gates calls SetGate for every voice: 1 + FM1_VOICES = 4
     *     entries.
     *
     * 152 x (1 + FM1_VOICES) = 152 x 4 = 608. FM1_NQ is 1024 -- the next
     * power of two, so the wrap is a mask rather than a division -- which
     * leaves 416 spare for the panel, where the largest single gesture is a
     * patch load at FM1_VOICES notes + FM1_VOICES gates.
     *
     * RE-DERIVED AFTER THE ENTRY GREW, because the entry size is the one
     * thing in that chain that changed. Every step of it counts MESSAGES and
     * ENTRIES and none of it counts bytes: a USB frame still carries 16
     * events, a block still spans at most 6 frame starts, EP1_ROOM still
     * leaves at most 56 in the ring, and a message still costs at most
     * 1 + FM1_VOICES entries. 608 <= 1024 holds unchanged, and test_mix's N9
     * prints both numbers so a future change to either is caught rather than
     * argued about.
     *
     * THE DRAIN IS NOT BUDGETED, and that is the other half of why the
     * bound holds. The parameter drain caps itself because a bit left set
     * is a parameter still owed and nothing is lost by owing it another
     * block; a note left in the queue is a note the player has already
     * played, and holding it back adds exactly the jitter this change
     * exists to bound. Draining to empty every block also makes 608 a
     * HIGH-WATER MARK rather than a steady-state: the queue starts every
     * interval empty, so the arrival bound IS the size bound.
     *
     * What that costs at the bound: 152 note applies, each an ApplyPitch
     * (a table lookup, two 32-bit divisions, a phase increment and four key
     * stores) plus a flag and an envelope gate -- call it 400 instructions,
     * so ~61,000 against a block of 1,393,152, or 4.4%. That is at the edge
     * of the four points of margin over a 96% steady state, and it is only
     * reachable from a host streaming 26,000 note messages a second. The
     * code this replaces did the same 152 applies in the same 5.8 ms, in
     * the main loop, while the interrupt rendered through the middle of
     * them. A real keyboard at the owner's "full 16/16ths at 145" is 9.7
     * notes a second: 0.06 events a block.
     *
     * ORDERING. Producer: write the entry, FM1_PUBLISH(), advance the write
     * index. Consumer: read the write index, FM1_PUBLISH(), read the entry.
     * The failure the barrier rules out is the index moving before the entry
     * is stored, which would let the drain apply a stale halfword. This is
     * the shape usb.c's mi_w / mi_r already has, and it is single
     * producer / single consumer in the strict sense: only the main loop
     * writes nq_w_, only the interrupt writes nq_r_, so neither
     * read-modify-write can be torn by the other.
     *
     * NOTE-OFF AND NOTE-ON TO THE SAME VOICE CANNOT REORDER because there
     * is only one queue and the drain walks it from nq_r_ to nq_w_ without
     * reordering or filtering -- which is the reason this is a queue at all
     * rather than a per-voice "latest note" slot. */
#define FM1_NQ      1024u           /* a power of two: the wrap is a mask */
#define FM1_NQ_MASK (FM1_NQ - 1u)

    enum {
        NEV_NOTE_ON = 0,            /* arg = MIDI note */
        NEV_NOTE_OFF,               /* arg unused */
        NEV_GATE,                   /* arg = 0 or 1 */
        NEV_STRIKE                  /* arg unused */
    };

    uint32_t   nq_[FM1_NQ];
    /* Free-running, masked only at the point of use. uint16 wraps at 65536,
     * which is a whole multiple of FM1_NQ, so (nq_w_ - nq_r_) is the exact
     * fill across the wrap -- the same trick mi_w / mi_r use. */
    uint16_t   nq_w_;
    uint16_t   nq_r_;
    uint16_t   nq_drop_;

    void PushNote(uint8_t kind, uint8_t voice, uint8_t arg, uint8_t vel = 0,
                  uint32_t stamp = 0)
    {
        uint16_t w = nq_w_;
        /* STAMPED HERE, in the producer, because here is where the event
         * arrived. Taking the clock in the drain would measure when the
         * interrupt got round to it, which is the quantisation being
         * removed. A caller with a better answer -- one that was handed the
         * event by an earlier interrupt -- passes it in. */
        if (!stamp) stamp = fm1_clock_now();
        if ((uint16_t)(w - nq_r_) >= FM1_NQ) {
            /* Unreachable by the arithmetic above. If it ever happens the
             * NEWEST is what goes: dropping the oldest instead would
             * reorder what has already been accepted, and a note-off
             * overtaking its note-on is a voice stuck on. */
            if (nq_drop_ != 0xFFFFu) nq_drop_++;
            return;
        }
        nq_[w & FM1_NQ_MASK] = (((stamp >> FM1_STAMP_SHIFT)
                                 & FM1_STAMP_MASK)       << 20) |
                               ((uint32_t)vel   << 13) |
                               ((uint32_t)kind  << 10) |
                               ((uint32_t)voice <<  7) |
                                (uint32_t)arg;
        FM1_PUBLISH();              /* the entry, THEN the index */
        nq_w_ = (uint16_t)(w + 1u);
    }

    /* Put the CONTROL half of one queued event into force, and return the
     * AUDIO half as NA_* bits for the renderer to apply at its sample. The
     * ISR side, and the only place a note reaches a DSP structure. */
    /* WHAT THIS VOICE DOES WITH AN OVERLAPPING NOTE, read where it is used.
     * A global rather than a voice parameter, so it is not in p[] and not
     * slewed -- there is nothing continuous between RETRIG and LEGATO to
     * slew through. Clamped, because a patch from a format that did not
     * have this carries a zero and a corrupt one could carry anything. */
    uint8_t NoteMode(uint8_t voice) const
    {
        uint8_t m = voice < FM1_VOICES ? g_[G_V1_NOTE + voice] : (uint8_t)NM_RETRIG;
        return m < NM_NMODES ? m : (uint8_t)NM_RETRIG;
    }

    uint8_t ApplyNoteCtl(uint32_t e);

    /* The audio half: the envelope gate and the oscillator strike. Called
     * from the voice render at the event's own sample -- and from the drain
     * itself for an event whose offset is zero, where the two halves
     * together are byte-for-byte the single ApplyNote this replaced. */
    void ApplyNoteAud(uint8_t voice, uint8_t act);

    /* Apply everything queued since the last block, in order, and leave
     * each event's audio half parked on its voice at its sample offset.
     * Called at the top of Render, before DrainPending. `chunk` is this
     * block's length: an offset is clamped inside it, so no event can be
     * left stranded past the end of the render. */
    void DrainNotes(uint32_t chunk);

    /* WHEN THE PREVIOUS BLOCK BEGAN, as a stored stamp.
     *
     * The PREVIOUS one, because an event drained now arrived during it --
     * that is the whole timeline: stamped in block N, drained at the top of
     * block N+1, applied at the same fraction through N+1 that it arrived
     * at through N. Written once per block at the top of Render, read only
     * by the drain, both inside the audio interrupt: no seam, no barrier.
     *
     * Zero when no clock is bound, which makes every difference zero and
     * every offset zero. */
    uint32_t   blk_stamp_;
    uint32_t   blk_stamp_prev_;

    /* --- PENDING APPLIES: how a knob reaches the engine ------------------
     *
     * SetParam and SetGlobal used to call ApplyParam / ApplyGlobal DIRECTLY
     * for anything the smoothing predicate excluded -- every ENUM, which is
     * ALGORITHM, a filter SLOPE, an FX TYPE, a reverb ROOM, CRUSH BITS. An
     * apply is not a store: it re-points a reverb's line bases, clears the
     * filter stages a new pole count does not use, reallocates slot state.
     * Running that from the MAIN LOOP means the audio interrupt can land on
     * any instruction of it and render the rest of its block out of a
     * half-written structure. One block of wreckage at 5.8 ms is a click,
     * and a click is what the owner reported ("the main sample zapper").
     *
     * So the main loop now only ever does two SINGLE-WORD stores -- the Q8
     * target, and a bit saying it moved -- and the ISR is the only thing
     * that touches a DSP structure. Render drains the bits at the top of
     * the block, beside SlewBlock. The cost is one block of latency on a
     * type change, well under the 60 ms repaint coalescing in drone.c.
     *
     * A BITMASK, not a queue and not a dirty range.
     *
     *   - A queue needs an overflow policy, and silently dropping a
     *     parameter change is a worse failure than the race it replaced:
     *     the instrument would simply not do what the knob said. A bitmask
     *     cannot overflow, because it has one bit per parameter and
     *     setting a bit twice is setting it once. It also COALESCES for
     *     free -- spinning an encoder ten times inside one block costs one
     *     apply of the final value, where a queue would cost ten.
     *   - A dirty range would degenerate to "everything". The parameters a
     *     menu touches are not neighbours: an FX TYPE is at G_FX_BASE and
     *     a filter SLOPE is in the voice block, so any range spanning both
     *     spans all 308 globals and the drain becomes a SnapParams.
     *
     * Sixteen words for the whole engine (62 voice parameters is two words
     * each, 308 globals is ten), which is 64 bytes and one load per word to
     * find nothing pending.
     *
     * THE ORDERING, which is the half that has to be argued rather than
     * measured. Producer: write tgt[] / gtgt_[], FM1_PUBLISH(), set the
     * bit. Consumer: read the word, FM1_PUBLISH(), read the target. The
     * failure the barrier rules out is the bit becoming visible BEFORE the
     * target: the ISR would see the bit, apply the OLD target, clear the
     * bit, and the change would be lost for good. The other direction is
     * harmless -- an interrupt between the target write and the bit lands
     * the change one block later, which is the latency we already accepted.
     *
     * The read-modify-write on the producer's side (|=) can be preempted
     * part-way, but it cannot LOSE a bit: the ISR only ever CLEARS and the
     * main loop only ever SETS, so a stale read-back can at worst resurrect
     * a bit the ISR has just finished applying. Re-applying is free --
     * ApplyParam and ApplyGlobal both short-circuit on an unchanged byte,
     * and the value is the one already in force in any case. */
#define FM1_PEND_VW ((NPARAM  + 31) / 32)       /* words per voice: 2 */
#define FM1_PEND_GW ((NGPARAM + 31) / 32)       /* words of globals: 11 */
#define FM1_PEND_W  (FM1_VOICES * FM1_PEND_VW + FM1_PEND_GW)    /* 16 */

    /* HOW MANY APPLIES ONE BLOCK MAY PAY FOR.
     *
     * Deferring the applies moves their cost out of the main loop and INTO
     * the audio interrupt, where the steady-state peak is already 96% and
     * the margin is four points (docs/MEASUREMENTS.md; the figures are in
     * test_change_cost). The most expensive single apply measured is a type
     * load onto a used delay line at 26,274 instructions, 1.89% of a block.
     * Two of them is 3.8% and fits; three does not.
     *
     * NOTHING IS DROPPED when the budget runs out -- the bits are state,
     * not a queue, so what is left simply drains next block. A human cannot
     * reach the cap at all: there is one encoder and one detent per 5.8 ms.
     * The cap exists for a burst arriving over MIDI, where the worst a
     * 31250-baud link can deliver is about 18 CCs per block; if every one
     * of those were an enum the tail would land in 9 blocks, 52 ms, still
     * inside the repaint coalescing. */
#define FM1_APPLY_PER_BLOCK 2u

    uint32_t   pend_[FM1_PEND_W];
    /* WHERE THE LAST DRAIN STOPPED. Without it the cap starves: the drain
     * would restart at voice 0 every block, so a sustained stream of voice
     * parameter changes would keep the globals pending for as long as it
     * lasted. Resuming here and wrapping once makes every word's turn come
     * round within FM1_PEND_W drains whatever else is arriving. */
    uint8_t    pend_cur_;

    void MarkParam(uint8_t voice, uint8_t param)
    {
        FM1_PUBLISH();                  /* the target, THEN the bit */
        pend_[voice * FM1_PEND_VW + (param >> 5)] |= 1u << (param & 31u);
    }
    void MarkGlobal(fm1_gidx_t param)
    {
        FM1_PUBLISH();
        pend_[FM1_VOICES * FM1_PEND_VW + (param >> 5)] |=
            1u << (param & 31u);
    }

    /* Apply what the main loop has asked for since the last block, up to
     * FM1_APPLY_PER_BLOCK of it. Called at the top of Render. */
    void DrainPending();

    /* Put `value` into force for real: store it in p[] and tell whichever
     * block owns it. Split out of SetParam so the slew can reach the same
     * code -- two copies of that switch would drift apart by the second
     * parameter anyone added. */
    void ApplyParam(uint8_t voice, uint8_t param, uint8_t value);
    void ApplyGlobal(fm1_gidx_t param, uint8_t value);

    /* fm1_gparam_is_smoothed, with the patchbay's slots RESOLVED.
     *
     * An FX slot is declared K_NUM in FM1_GDEF -- it must be, since one
     * index is ROOM on a reverb and SLOPE on a filter -- so the free
     * function cannot tell an enum from a level there and walked all of
     * them. Only something holding the rack can, which is why this is a
     * member and why every caller inside the engine uses it instead. */
    int GSmoothed(fm1_gidx_t param) const;

    /* One slew step for everything in flight. Called once per block. */
    void SlewBlock();

    /* Render voices [lo, hi) into accumulator set `set`, clearing what it
     * fills. The job the second core is handed; see fm1_par.h's contract. */
    void RenderVoiceRange(uint32_t chunk, uint8_t lo, uint8_t hi, uint8_t set,
                          const uint8_t *fx_act, uint32_t fx_n,
                          const uint8_t *mix_live);

    /* Fold set 1 into set 0 at the join. */
    void JoinVoiceSets(uint32_t chunk, const uint8_t *fx_act, uint32_t fx_n,
                       const uint8_t *mix_live);

    /* --- the two halves of a block AFTER the voices ----------------------
     *
     * Pulled out of Render so that the rack can be handed to the worker
     * while this core renders the NEXT block's voices. They take their
     * buffers rather than reading the members, which is the whole point:
     * when the rack is pipelined it works on the other epoch's set while
     * the voices fill this one.
     *
     * The extraction is a pure refactor and was verified to leave every
     * golden render byte-identical before the pipeline existed -- a
     * refactor and a concurrency change landing together cannot be told
     * apart when something breaks. */
    typedef int32_t (*ChanBuf)[FM1_BLOCK * 2];

    /* The patchbay: every live channel's effect, then its cables. A cable
     * pointing BACKWARD still forces the per-sample interleave, exactly as
     * before -- that decision is made in here, on whichever core runs it,
     * and pipelining changes only WHICH BLOCK it is made about. */
    void RackBlock(uint32_t chunk, int32_t *bus, ChanBuf fxin, ChanBuf mixin,
                   const uint8_t *fx_act, uint32_t fx_n,
                   const uint8_t *mix_live);

    /* Haas, the mix buses, master, the limiter and the meters: everything
     * between the rack and `out`. Stays on THIS core even when the rack is
     * pipelined, so master and the bus levels are read where they always
     * were and no global parameter crosses the core boundary. */
    void PostBlock(uint32_t chunk, int16_t *out, int32_t *bus, ChanBuf mixin,
                   const uint8_t *mix_live);

    /* The pipelined rack, as the worker runs it: the previous block's
     * patchbay over the previous block's buffers. A no-op before the first
     * block has been banked. */
    void RunPipedRack();

    /* The hand-over. A worker takes a plain C function pointer, so the job
     * is a static and the block's details are parked in these across it --
     * safe because one Drone renders at a time and nothing may touch them
     * between run() and wait(). */
    static void ParVoiceJob(uint32_t from);
    /* The same hand-over with the previous block's rack tacked on the end.
     * One job, not two: a second run()/wait() pair would cost another
     * hand-over (~2 points, measured) to overlap nothing. */
    static void ParPipeJob(uint32_t from);
    static Drone         *par_self_;
    static uint32_t       par_chunk_;
    static const uint8_t *par_fx_act_;
    static uint32_t       par_fx_n_;
    static const uint8_t *par_mix_live_;

    /* HOW MANY VOICES STAY ON THIS CORE. FM1_VOICES hands nothing over and
     * is the default, so a build that never calls SetSplit behaves exactly
     * as it did before the second core existed.
     *
     * Two is the measured balance for three voices: ~46 points of the 96
     * here against ~23 there, with the rack's ~27 landing on this core
     * until that moves across as well. */
    uint8_t    split_;

    /* --- the pipeline's state -------------------------------------------
     *
     * `pipe_on_` is what was asked for, `pipe_live_` is what the last block
     * managed, and `pipe_held_` is what is banked: a block of voices that
     * has been rendered and joined but whose rack has not run yet.
     *
     * They are separate on purpose. A build with no worker, a unit whose
     * core 1 never started and a core held after a lost job all have to
     * come out at "the rack runs here, on this block, with no latency",
     * and the only honest way to report that is a second flag. */
    uint8_t    pipe_on_;
    uint8_t    pipe_live_;
    uint8_t    pipe_held_;      /* epoch_^1 holds a block awaiting its rack */
    uint8_t    pipe_epoch_;     /* which half that block is in */
    uint32_t   pipe_chunk_;     /* how many frames of it */
    uint32_t   pipe_fx_n_;
    uint8_t    pipe_fx_act_[FM1_FX_CHANS];
    uint8_t    pipe_mix_live_[FM1_MIX_CHANS];
    /* Set by the worker when it has finished the rack half of a pipe job,
     * read by this core if the job is then lost. Without it a lost job
     * would re-run a rack that had already run, and the rack is the one
     * part of a block that is NOT safe to run twice: it is 128 KiB of
     * delay line being read, modified and written. See the fallback. */
    volatile uint8_t pipe_rack_done_;

    /* WHICH HALF THIS BLOCK'S VOICES FILL. Flipped once a block when the
     * pipeline is live, so the worker can read the other half; pinned at 0
     * otherwise, which is why an unpipelined build renders byte for byte
     * as it did before any of this existed. */
    uint8_t    epoch_;

    /* Walk all thirty-two matrix slots and rewrite the accumulators. Once
     * per block, before any voice renders -- the use sites read what this
     * leaves behind, so running it late would deliver last block's
     * modulation to this block's audio. */
    void ModBlock();

    /* Evaluate one source for one voice, Q15 bipolar. `vi` is which voice's
     * DRIFT and VCA to read; for a target that is not a voice it is 0, and
     * the comment at the call site says why that is the honest answer. */
    int32_t ModSrc(uint8_t src, uint8_t vi) const;

    /* Push the modulated value of every live global target through its
     * setter. Global targets are not read from an accumulator the way voice
     * ones are -- an effect parameter reaches the DSP through a setter that
     * recomputes a coefficient, so the matrix has to call it. */
    void ModPushGlobals();

    /* A global parameter with its modulation folded in, 0..127. For the
     * targets that have no setter to push through -- the mix buses, master,
     * spread -- read through this where the value is used. */
    uint8_t ModGlobal(uint8_t target, fm1_gidx_t param) const;

    /* What the matrix is delivering to destination n of this voice, Q15
     * bipolar. One array read now: ModBlock has already summed every slot
     * aimed here. Each caller scales it into its own units, because a
     * full-depth swing means +-12 semitones on pitch and +-64 steps on a
     * level, and nothing sensible can average the two. */
    int32_t ModOf(const DroneVoice &d, uint8_t n) const
    { return n < MD_NDEST ? d.mod[n] : 0; }

    /* A 0..127 parameter with its modulation already folded in and clamped.
     * ApplyPitch and the per-block filter update must agree on what a
     * modulated cutoff IS, or whichever runs last silently wins. */
    uint8_t EffParam(const DroneVoice &d, uint8_t param, uint8_t dest) const;
    int32_t EffCutP(const DroneVoice &d, uint8_t param, uint8_t dest) const;

    DroneVoice v_[FM1_VOICES];
    uint8_t    g_[NGPARAM];         /* in force now, as DroneVoice::p */
    int16_t    gtgt_[NGPARAM];  /* Q8, as gacc_ */
    int16_t    gacc_[NGPARAM];

    /* The matrix's GLOBAL half: what it is delivering to the effect
     * channels, the mix buses, master and spread. Q15 bipolar.
     *
     * Indexed by `target - MT_FBASE` rather than through a second enum,
     * because the global targets are already one contiguous run at the top
     * of the target map and a mapping table would be a thing to get wrong.
     *
     * `gmod_live_` remembers which entries were pushed last block. Without
     * it, unplugging a slot leaves its last value standing: the setter was
     * called with base+mod for as long as the row existed and then simply
     * stopped being called, so a reverb stayed at whatever decay the LFO
     * happened to be passing through. One flag, one extra push. */
    int16_t    gmod_[FM1_GMOD_N];
    uint8_t    gmod_live_[FM1_GMOD_N];

    /* Four shared modulators, stepped once per block. Shared is the point:
     * the per-voice wander is already what fm1_drift.h does, and these give
     * the opposite -- all four voices moving together. */
    fm1_lfo_t  lfo_[FM1_LFOS];
    q15_t      lfo_out_[FM1_LFOS];  /* this block's value, for the screen */

    /* The four MODULATION envelopes. Global, and separate from the VCA
     * envelope each voice carries -- that one has to stay per-voice because
     * every voice needs its own amplitude contour, which is exactly why it
     * could not double as a modulation source. */
    /* What restarts each LFO, and the gate it last saw -- an LFO bound to a
     * voice starts WITH the note rather than wherever it happened to be. */
    uint8_t    lfo_trig_[FM1_LFOS];
    uint8_t    lfo_gate_[FM1_LFOS];

    fm1_env_t  menv_[FM1_MOD_ENVS];
    q15_t      menv_out_[FM1_MOD_ENVS];
    uint8_t    menv_trig_[FM1_MOD_ENVS];    /* ENT_*, what gates it */
    uint8_t    menv_loop_[FM1_MOD_ENVS];
    /* LFP_* per envelope. POS is native and is the default; see G_EN_POL. */
    uint8_t    menv_pol_[FM1_MOD_ENVS];
    /* DroneVoice::strikes as this envelope last saw it. Its own copy, so
     * four envelopes on one voice each see that voice's note. */
    uint8_t    menv_strike_[FM1_MOD_ENVS];

    /* HAAS: a few milliseconds of delay on one channel. Below the echo
     * threshold the ear fuses the two and localises toward the earlier one,
     * so the image widens without the tone changing -- no filter, no EQ.
     *
     * 1536 samples is 34.8 ms at 44.1 kHz, past the 30 ms where it starts
     * being heard as a distinct repeat rather than as width. 3 KiB. */
    int16_t    haas_[1536];
    uint32_t   haas_w_;
    int8_t     haas_side_;      /* -1 left, +1 right, 0 off */
    uint8_t    meter_[FM1_VOICES];      /* see Meter() */
    uint8_t    clip_[FM1_VOICES];       /* blocks of red remaining */
    uint32_t   blocks_;        /* blocks rendered, for drift scheduling */

    /* The mix bus. int32 so voices accumulate with headroom and saturation
     * happens ONCE, after master -- not on every voice add, which distorted
     * the mix rather than limiting it. 2 KiB; a member rather than a local
     * because the user stack is only ~24 KiB.
     *
     * TWO OF EACH, and the second one is the pipeline's whole RAM cost
     * (18 KiB: 2 for the bus, 8 for the FX inputs, 8 for the mix buses).
     *
     * While the rack is pipelined, THREE epochs are live inside one block:
     * this core's voices and the worker's voices, both of block N, and the
     * joined block N-1 that the rack is chewing on. Sets 0 and 1 are the
     * first two -- they always were -- and this pair ping-pongs to be the
     * third. Ping-pong rather than a copy, because copying 18 KiB a block
     * would cost about a point of what the move is buying.
     *
     * `epoch_` selects. It never moves off 0 unless the pipeline is live. */
    int32_t    bus_[2][FM1_BLOCK * 2];

    /* The FX patchbay. Shared, so its cost is paid once rather than per
     * voice, and routed per node rather than ordered. */
    fx_rack_t  rack_;
    /* FRAMES PER QUARTER, Q8, 0 = no clock. The rack keeps its own copy
     * because fx_rack_set_tempo is reachable without a Drone; this one is
     * for the LFOs, and for re-deriving a rate when SYNC is turned on
     * BETWEEN pulses rather than by one. */
    uint32_t   lfo_fpq_q8_ = 0;

    /* What the voices routed to each effect channel this block. Separate from
     * bus_ because bus_ is the master output -- a voice set to DEST_OUT goes
     * straight there and never touches these. 8 KiB. */
    int32_t    fxin_[2][FM1_FX_CHANS][FM1_BLOCK * 2];

    /* The four MIX BUSES. Whatever points at one of these -- voices or effect
     * channels alike -- sums here; the bus then applies its own level and pan
     * and goes to bus_. No destination of its own, so no cycle is possible
     * through a bus and none of the rack's feedback analysis applies to them.
     * 8 KiB. */
    /* One voice's stereo output, before it is handed to its cables.
     *
     * The voice used to write straight into its single destination from
     * inside the sample loop. With four cables that would mean up to four
     * scattered writes per sample; rendering once here and distributing the
     * BLOCK afterwards costs one buffer and turns the fan-out into the same
     * cheap add-loop the patchbay uses. 2 KiB, reused by every voice. */
    int32_t    vout_[FM1_BLOCK * 2];

    int32_t    mixin_[2][FM1_MIX_CHANS][FM1_BLOCK * 2];

    /* THE SECOND ACCUMULATOR SET: core 1's copy of everything a voice adds
     * into. 20 KiB, in .pool, which had 75 KiB spare.
     *
     * Two cores cannot accumulate into one buffer -- `sink[i] += ...` from
     * both is a race on every sample of every block, and the kind that
     * corrupts quietly rather than crashing. So each core fills its own set
     * and JoinVoiceSets folds this one into the other once, after the
     * worker has answered.
     *
     * The join is cheap next to what it buys: one add per live sample,
     * against half a block of voices rendered somewhere else. (SLOOP calls
     * the same thing `acc[0] += acc[1]`.)
     *
     * Only the VOICE phase needs two sets. Everything after the join -- the
     * rack, the buses, master -- runs on ONE set, whichever `epoch_` names;
     * the pipeline moves which block that set belongs to, not how many of
     * them the join has to fold. */
    int32_t    xbus_[FM1_BLOCK * 2];
    int32_t    xfxin_[FM1_FX_CHANS][FM1_BLOCK * 2];
    int32_t    xmixin_[FM1_MIX_CHANS][FM1_BLOCK * 2];
    int32_t    xvout_[FM1_BLOCK * 2];
    uint8_t    mixmeter_[FM1_MIX_CHANS];

    /* The SUM: one meter, and a rolling trace of what left the instrument.
     *
     * The trace is peak-per-slice rather than every sample -- 240 pixels
     * cannot show 44,100 of them, and the thing worth seeing on a drone is
     * the envelope of the sound, not its waveshape. One slice per 32 frames
     * gives eight points a block and fills the window in about 93 ms, which
     * reads as movement rather than as a strobe. */
    uint8_t    summeter_;
    uint8_t    scope_[FM1_SCOPE_POINTS];
    uint8_t    scope_w_;
};

}  // namespace fm1

#endif /* FM1_DRONE_H */
