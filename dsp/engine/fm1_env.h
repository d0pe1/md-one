/* SPDX-License-Identifier: MIT
 *
 * The per-voice VCA envelope: AHDSR.
 *
 *     ATTACK   silence to full
 *     HOLD     stay at full for a while
 *     DECAY    fall to the sustain level
 *     SUSTAIN  stay there as long as the gate is open
 *     RELEASE  fall to silence when it closes
 *
 * HOLD is the one that earns its place on a drone instrument. A long attack
 * into an immediate decay never actually arrives anywhere -- the two curves
 * meet and the peak is a corner you cannot hear. A hold segment gives the top
 * of the swell somewhere to sit, which is the difference between a pad that
 * breathes and one that merely wobbles. It is also what makes AD-with-no-
 * sustain usable as a percussive hit.
 *
 * Every segment is one-pole exponential, from the rate table in
 * fm1_env_table.h. Exponential rather than linear because a linear amplitude
 * fade is only -6 dB at its halfway point: nearly all the audible change
 * happens in the last fraction, so it sounds like the note hangs and then
 * drops. A one-pole approach is roughly linear in dB, which is what fading
 * sounds like.
 *
 * Q24 state. Q15 is too coarse at the slow end -- the coefficient there
 * rounds to 1, turning a documented 32 second fade into 3.4 seconds.
 *
 * This block also exists to stop a click. The gate used to be
 * `if (!gate) continue;`, which stops a voice mid-waveform: a step straight
 * to zero, on every mute, on every voice.
 *
 * Plain C; dsp/tests exercises it directly.
 */
#ifndef FM1_ENV_H
#define FM1_ENV_H

#include "../shared/fm1_env_table.h"
#include "../shared/fm1_fixed.h"

#define FM1_ENV_BITS  24
#define FM1_ENV_ONE   (1 << FM1_ENV_BITS)

enum {
    ENV_IDLE = 0,
    ENV_ATTACK,
    ENV_HOLD,
    ENV_DECAY,
    ENV_SUSTAIN,
    ENV_RELEASE,
    ENV_STAGES
};

static const char *const FM1_ENV_STAGE_NAME[ENV_STAGES] = {
    "---", "ATK", "HLD", "DEC", "SUS", "REL"
};

/* What the envelope IS, which on this instrument is mostly a question about
 * the gate rather than about the curve.
 *
 * RELEASE measured correct from the day it was written -- 0.01 s, 0.45 s and
 * 32.11 s at 0, 64 and 127 -- and still appeared to do nothing, because
 * nothing a player does closes the gate. A note-off is ignored by design
 * ("a note is a decision to sound, not a gesture held down"), so MUTE was
 * the only gesture in the instrument that could reach RELEASE. The knob was
 * not broken; it was unreachable.
 *
 *   DRONE    a note latches. Note-off is ignored, as before, and RELEASE is
 *            reached only by MUTE. This is the instrument's own idea of
 *            itself and stays the default.
 *   ANALOG   note-off releases. Exponential segments, roughly linear in dB,
 *            which is what a fade sounds like.
 *   DIGITAL  note-off releases. Straight-line segments -- it ARRIVES rather
 *            than approaches, which is a sampler's envelope rather than an
 *            RC curve.
 *
 * The two are matched by ear, not by stopwatch. At RELEASE 100 the straight
 * line reaches silence in 4.05 s while the exponential takes 5.83 s, but the
 * exponential spends the last 3.8 s of that below a tenth of full scale,
 * inaudible. Measured against the -20 dB point instead -- 2.03 s -- the two
 * fall over the same stretch of time, which is the comparison a player
 * makes. make -C dsp envshape prints both.
 *
 * Only DIGITAL changes anything in here. DRONE and ANALOG differ purely in
 * what the firmware does with a key release, so the engine does not need to
 * tell them apart. */
enum {
    ENV_M_DRONE = 0,
    ENV_M_ANALOG,
    ENV_M_DIGITAL,
    ENV_M_NMODES
};

static const char *const FM1_ENVMODE_NAME[ENV_M_NMODES] = {
    "DRONE", "ANALOG", "DIGITAL"
};

typedef struct {
    int32_t  level;         /* current gain, Q24 */
    int32_t  sustain;       /* sustain level, Q24 */

    uint32_t a_attack;      /* segment rates, Q24, from fm1_env_a[] */
    uint32_t a_decay;
    uint32_t a_release;

    /* The same three segments as STRAIGHT LINES, for ENV_M_DIGITAL. Kept
     * beside the rates rather than derived in the sample loop: they change
     * only when a knob moves, and a 64-bit multiply per sample to rediscover
     * a constant is the block-rate lesson this project has relearned four
     * times. */
    uint32_t l_attack, l_decay, l_release;

    uint32_t hold_len;      /* samples */
    uint32_t held;

    uint8_t  stage;
    uint8_t  gate;
    uint8_t  mode;          /* ENV_M_* */
    /* SHAPE, per segment: 0 is a straight line, 127 is the exponential.
     *
     * ANALOG and DIGITAL are the two ends of this, which is why they are
     * modes on the VCA envelope and knobs on the modulation ones -- the VCA
     * envelope's mode is really about the GATE (whether note-off releases
     * it) and takes a shape with it, while a modulation envelope has a
     * trigger instead and only needs the shape.
     *
     * Attack gets its own because the two ends of an envelope want opposite
     * things: a percussive attack wants the straight line (it ARRIVES), a
     * percussive release wants the exponential (it trails). */
    int8_t   curve_a, curve_r;

    /* WHERE THE CURRENT SEGMENT STARTED, and which segment that was.
     *
     * The exponential only ever needs the distance REMAINING, which is
     * target minus level and costs nothing to know. The logarithm needs the
     * distance TRAVELLED, and that is not recoverable from the level alone:
     * a release begins wherever the key was let go, and an attack that
     * retriggers mid-note begins wherever it had got to.
     *
     * Updated lazily in the tick, by noticing the stage changed, rather than
     * at the nine places that assign one. Those nine include a retrigger, a
     * hard reset and three ends of segments; a rule that lives in one place
     * cannot be forgotten at the tenth. */
    int32_t  seg_from;
    uint8_t  seg_stage;
} fm1_env_t;

/* THE CURVE KNOB IS BIPOLAR. 64 is the straight line, 127 the exponential,
 * 0 the logarithm -- so one knob bends a segment either way from linear
 * instead of only toward the exponential.
 *
 * The two halves are scaled separately because they are not the same size:
 * 64 counts sit below the centre and 63 above it. Mapping each onto the full
 * 0..127 the blend expects is what lets both ends REACH their pure curve --
 * with one shared scale the exponential end would stop at 126 of 127, and a
 * knob at its maximum would sound and draw 1% short of the thing it names. */
static inline int32_t fm1_env_curve_signed(uint8_t v)
{
    if (v > 64) return  ((int32_t)(v - 64) * 127) / 63;
    if (v < 64) return -((int32_t)(64 - v) * 127) / 64;
    return 0;
}

/* The straight-line step that covers the same ground in the same time.
 *
 * A one-pole settles in about 4.6 time constants and its time constant is
 * 2^24 / a samples, so a segment lasts 4.6 * 2^24 / a samples. A line
 * crossing full scale in that many samples advances a / 4.6 each sample;
 * 28494 / 2^17 is 1 / 4.6.
 *
 * Never zero while the rate is not, or the segment would stall for ever at
 * the slow end -- the exponential path has the snap below to finish it, a
 * line has nothing. */
static inline uint32_t fm1_env_lin(uint32_t a)
{
    uint32_t l = (uint32_t)(((uint64_t)a * 28494u) >> 17);
    return (a && !l) ? 1u : l;
}

static inline void fm1_env_init(fm1_env_t *e)
{
    e->level = 0;
    e->sustain = FM1_ENV_ONE;
    e->a_attack = e->a_decay = e->a_release = fm1_env_a[0];
    e->l_attack = e->l_decay = e->l_release = fm1_env_lin(fm1_env_a[0]);
    e->hold_len = 0;
    e->held = 0;
    e->stage = ENV_IDLE;
    e->gate = 0;
    e->mode = ENV_M_DRONE;
    e->curve_a = e->curve_r = 127;      /* exponential, as it always was */
    e->seg_from = 0;
    e->seg_stage = ENV_IDLE;
}

static inline void fm1_env_set_mode(fm1_env_t *e, uint8_t m)
{ e->mode = m < ENV_M_NMODES ? m : ENV_M_DRONE; }

/* Both take the KNOB, 0..127, and store the signed blend the tick wants --
 * so the conversion happens when a knob moves rather than per sample, and
 * there is one definition of where the centre is. */
static inline void fm1_env_set_curve_a(fm1_env_t *e, uint8_t v)
{ e->curve_a = (int8_t)fm1_env_curve_signed(v); }
static inline void fm1_env_set_curve_r(fm1_env_t *e, uint8_t v)
{ e->curve_r = (int8_t)fm1_env_curve_signed(v); }

/* The rate for a Q8 knob position -- the coarse byte plus its fraction.
 *
 * Fine editing only exists where the ENGINE reads the fraction. These four
 * times were added to Drone::HasFine without this, so SHIFT offered a
 * sub-step on a control that still quantised to the byte: a gesture with no
 * effect, which is the one failure this project keeps paying for. The test
 * missed it because it asserted the LIST rather than the behaviour.
 *
 * Geometric interpolation would be the exact thing -- the table is
 * exponential -- but linear between adjacent entries is within 0.4% of it
 * at this spacing, and 0.4% of a time constant is not audible. */
static inline uint32_t fm1_env_rate_q8(int32_t q8)
{
    int32_t i, f;
    uint32_t a, b;

    if (q8 < 0) q8 = 0;
    if (q8 > 127 << 8) q8 = 127 << 8;
    i = q8 >> 8;
    f = q8 & 255;
    if (i >= 127 || !f) return fm1_env_a[i];
    a = fm1_env_a[i];
    b = fm1_env_a[i + 1];
    /* The table FALLS as the knob rises, so this interpolates downward. */
    return a - (uint32_t)(((uint64_t)(a - b) * (uint32_t)f) >> 8);
}

static inline void fm1_env_set_attack_q8(fm1_env_t *e, int32_t q8)
{ e->a_attack = fm1_env_rate_q8(q8); e->l_attack = fm1_env_lin(e->a_attack); }
static inline void fm1_env_set_attack(fm1_env_t *e, uint8_t v)
{ fm1_env_set_attack_q8(e, (int32_t)(v & 127) << 8); }

static inline void fm1_env_set_decay_q8(fm1_env_t *e, int32_t q8)
{ e->a_decay = fm1_env_rate_q8(q8); e->l_decay = fm1_env_lin(e->a_decay); }
static inline void fm1_env_set_decay(fm1_env_t *e, uint8_t v)
{ fm1_env_set_decay_q8(e, (int32_t)(v & 127) << 8); }

static inline void fm1_env_set_release_q8(fm1_env_t *e, int32_t q8)
{ e->a_release = fm1_env_rate_q8(q8); e->l_release = fm1_env_lin(e->a_release); }
static inline void fm1_env_set_release(fm1_env_t *e, uint8_t v)
{ fm1_env_set_release_q8(e, (int32_t)(v & 127) << 8); }

static inline void fm1_env_set_sustain(fm1_env_t *e, uint8_t v)
{ e->sustain = ((int32_t)(v & 127) * FM1_ENV_ONE) / 127; }

/* HOLD reuses the rate table rather than carrying a second one.
 *
 * A one-pole's time constant in samples is 2^24 / a, so inverting the
 * coefficient recovers the same geometric 0.4 ms .. 7 s sweep the other
 * segments use -- which means HOLD's knob feels like theirs, for free. The
 * divide is 32-bit and happens on a knob turn, not per sample; only 64-bit
 * division is forbidden (docs/RULES.md). */
/* THE KNOB AS A LENGTH IN SAMPLES, pulled out of the setter below because
 * the GLIDE wants exactly this and a second copy of it would be a second
 * answer to "how long is a knob". Zero below the first step, so a control at
 * 0 is instant rather than merely brief -- a portamento knob at zero that
 * still smears is a knob that is broken, and the same is true of HOLD. */
static inline uint32_t fm1_env_hold_samples(int32_t q8)
{
    uint32_t a = fm1_env_rate_q8(q8);
    return (q8 >= 256 && a) ? (uint32_t)FM1_ENV_ONE / a : 0u;
}

static inline void fm1_env_set_hold_q8(fm1_env_t *e, int32_t q8)
{
    e->hold_len = fm1_env_hold_samples(q8);
}
static inline void fm1_env_set_hold(fm1_env_t *e, uint8_t v)
{ fm1_env_set_hold_q8(e, (int32_t)(v & 127) << 8); }

static inline void fm1_env_gate(fm1_env_t *e, uint8_t on)
{
    if (on) {
        /* Retrigger from wherever it is, rather than from zero: restarting
         * the attack from silence on a voice that is already sounding is a
         * click, which is the thing this block exists to avoid. */
        e->stage = ENV_ATTACK;
        e->held = 0;
        e->gate = 1;
    } else {
        if (e->stage != ENV_IDLE) e->stage = ENV_RELEASE;
        e->gate = 0;
    }
}

/* Jump straight to the end state, for a hard kill that must not ring on.
 * SHIFT+MUTE uses this; MUTE alone closes the gate and lets RELEASE run
 * (docs/SIGNAL_PATH.md, OPEN-2). */
static inline void fm1_env_reset(fm1_env_t *e)
{
    if (e->gate) { e->level = FM1_ENV_ONE; e->stage = ENV_SUSTAIN; }
    else         { e->level = 0;           e->stage = ENV_IDLE; }
    e->held = 0;
}

/* True when the voice contributes nothing and can be skipped entirely.
 *
 * Level alone is not enough: an attack starts at zero and must not be
 * skipped before it has risen. A sustain of zero IS skippable, which is what
 * makes an AD percussive patch cost nothing once it has decayed. */
static inline int fm1_env_idle(const fm1_env_t *e)
{
    return e->level == 0 && e->stage != ENV_ATTACK;
}

/* One sample. Returns the gain in Q24. */
static inline int32_t fm1_env_tick(fm1_env_t *e)
{
    int32_t target;
    uint32_t a, lin;

    switch (e->stage) {
    case ENV_HOLD:
        /* Flat at the top. The only segment that is a counter rather than a
         * curve, and the reason a slow swell has an audible peak instead of
         * a corner where two curves meet. */
        if (++e->held >= e->hold_len) e->stage = ENV_DECAY;
        return e->level;

    case ENV_SUSTAIN:
        /* Re-read every sample so moving the SUSTAIN knob while a voice is
         * held does something, instead of waiting for the next note. */
        e->level = e->sustain;
        return e->level;

    case ENV_IDLE:
        return 0;

    case ENV_ATTACK:  target = FM1_ENV_ONE; a = e->a_attack;  lin = e->l_attack;  break;
    case ENV_DECAY:   target = e->sustain;  a = e->a_decay;   lin = e->l_decay;   break;
    default:          target = 0;           a = e->a_release; lin = e->l_release; break;
    }

    /* 64-bit multiply, then a shift. The chip has no 64-bit DIVIDE, which is
     * the rule; multiplication is fine and is what makes Q24 affordable.
     *
     * TAKEN ON THE MAGNITUDE AND SIGNED BACK, because `>>` on a signed
     * product is an arithmetic shift: it FLOORS, it does not divide. Rising
     * segments were fine -- a positive product truncates toward zero and the
     * snap below fires. Falling ones never could: floor of any value between
     * -1 and 0 is -1, never 0, so DECAY and RELEASE could not reach the
     * `delta == 0` test at all and ended only by arriving one LSB per sample.
     *
     * At RELEASE 127 that meant the exponential finished at 25 s with the
     * level still at 1.85% of full, and then crawled LINEARLY for another 7
     * seconds to reach zero -- in a file whose whole premise is that the
     * segments are exponential. Worse, fm1_env_idle() needs level == 0, so
     * the voice was not skipped for any of it: about 59 million cycles of
     * full voice render, a third of a second of it below -60 dBFS.
     *
     * This is the FOURTH time this project has shipped a floored negative
     * shift -- detune, the comb's tuning, the resonator's, and now this. */
    int32_t diff = target - e->level;
    int32_t mag  = diff < 0 ? -diff : diff;
    int32_t step, se, sl, delta, trav, total;
    int32_t cv = (e->stage == ENV_ATTACK) ? e->curve_a : e->curve_r;

    /* DIGITAL is the straight line, whatever the curves say -- it is a mode
     * about what the envelope IS. (The VCA envelope has curve knobs now, and
     * this is what stops them contradicting the mode.) */
    if (e->mode == ENV_M_DIGITAL) cv = 0;

    /* The segment changed under us: remember where this one set out from.
     * See seg_from above for why it is noticed here and not assigned at the
     * stage transitions themselves. */
    if (e->stage != e->seg_stage) {
        e->seg_stage = (uint8_t)e->stage;
        e->seg_from  = e->level;
    }

    /* A straight line ARRIVES; clamped to what is left so it lands exactly
     * on the target rather than stepping past it and sawing back, and so the
     * snap below still fires to end the segment. */
    sl = (int32_t)lin;
    if (sl > mag) sl = mag;

    if (cv > 0) {
        /* EXPONENTIAL: the step is a fraction of what is LEFT, so it starts
         * fast and trails off. Blended with both ends exact -- at 127 the
         * shift would leave 0.8% of the line in an envelope that says it is
         * fully exponential. */
        se = (int32_t)(((int64_t)mag * (int64_t)a) >> FM1_ENV_BITS);
        step = cv >= 127 ? se : sl + (((se - sl) * cv) >> 7);
    } else if (cv < 0) {
        /* LOGARITHMIC: the step is a fraction of what has been TRAVELLED, so
         * it creeps away from the start and arrives at speed. It is the
         * exponential turned through half a turn, which is why it reads off
         * the same rate table.
         *
         * The seed matters. Travelled is zero on the segment's first sample
         * and a fraction of zero never moves, so the distance is floored at
         * a 256th of the segment. That number is not free choice: growth
         * from the seed is geometric, so the segment lasts log2(256) = 8
         * doublings, about 5.5 time constants, against the exponential's
         * 4.6. Seeding at an LSB instead would be 24 doublings and make a
         * logarithmic segment over three times longer than the exponential
         * one the same knob position asks for -- the CURVE control would be
         * silently retiming the envelope. */
        int32_t ncv = -cv;
        total = target - e->seg_from;
        if (total < 0) total = -total;
        trav = e->level - e->seg_from;
        if (trav < 0) trav = -trav;
        se = (int32_t)(((int64_t)((total >> 8) + trav) * (int64_t)a)
                       >> FM1_ENV_BITS);
        step = ncv >= 127 ? se : sl + (((se - sl) * ncv) >> 7);
    } else {
        step = sl;
    }

    /* The logarithm accelerates into the target, so unlike the other two it
     * can ask for more than is left. */
    if (step > mag) step = mag;
    delta = diff < 0 ? -step : step;

    /* An exponential approaches but never arrives, and in integer arithmetic
     * it stalls outright once the remaining distance times the coefficient
     * rounds to zero. So when the step rounds to nothing, go the rest of the
     * way -- and that is also what ends the segment.
     *
     * The stall distance is 1/a, which is NOT a constant: 18 counts at the
     * fast end, 310,000 at the slow end. A fixed threshold near the target
     * therefore works for fast envelopes and silently leaves slow ones 1.9%
     * short, which is exactly what the first version did. Testing the STEP
     * rather than the distance adapts to whatever rate is loaded.
     *
     * `step >= mag` ends it from the other side, which the logarithm needs:
     * it arrives at full speed and would otherwise reach the target with a
     * step still to give and sit there, the segment never ending. The clamp
     * above makes the two conditions meet exactly. For the straight line
     * this fires one sample earlier than the old stall test did -- the line
     * had already landed on the target and spent a sample proving its next
     * step was zero. */
    if (delta == 0 || step >= mag) {
        e->level = target;
        switch (e->stage) {
        case ENV_ATTACK:
            e->held = 0;
            e->stage = e->hold_len ? ENV_HOLD : ENV_DECAY;
            break;
        case ENV_DECAY:   e->stage = ENV_SUSTAIN; break;
        default:          e->stage = ENV_IDLE;    break;   /* release */
        }
    } else {
        e->level += delta;
    }

    return e->level;
}

/* ADVANCE BY A WHOLE BLOCK, and return exactly what the last of n calls to
 * fm1_env_tick would have returned.
 *
 * This is a speed change and nothing else. dsp/tests/test_env.cc holds the
 * two forms against each other sample for sample -- level, stage, hold
 * counter, segment origin -- across every stage, both curves, both modes and
 * block sizes that divide nothing. If it ever stops being an identity the
 * build says so.
 *
 * WHY IT IS WORTH HAVING. A modulation envelope's output is read ONCE a
 * block: Drone::Render advances it 256 times and keeps the last number. Two
 * of the five stages do the SAME THING on every one of those samples --
 * SUSTAIN re-assigns a constant, IDLE returns zero -- and SUSTAIN is where
 * an envelope spends nearly all of its life, including from boot, because
 * G_EN*_SUS defaults to 127 and G_EN*_TRIG to FREE. Measured on pi32v2 with
 * scripts/measure-drone-cycles.sh, the four modulation envelopes at their
 * default sustain cost 15,564 cycles a block: 39% of the engine's entire
 * fixed per-block overhead, to recompute four numbers that have not changed
 * and that an empty matrix does not read.
 *
 * WHAT IS NOT SHORT-CIRCUITED, and why. ATTACK, DECAY and RELEASE move on
 * every sample -- the step is a fraction of what is left (or of what has
 * been travelled), so the trajectory is not a closed form a block step could
 * jump along without changing the curve. Those still tick one at a time.
 * HOLD is a counter rather than a curve and so CAN be jumped, but only to
 * the exact sample it would have ended on: landing the handover to DECAY on
 * a block boundary instead would retime every envelope with a HOLD by up to
 * 5.8 ms, which is a change to the sound and not a change to its cost.
 *
 * The VCA envelope keeps calling fm1_env_tick per sample. Its value IS read
 * per sample -- that is the whole point of it -- so there is nothing here
 * for it to save. */
static inline int32_t fm1_env_block(fm1_env_t *e, uint32_t n)
{
    /* The tick loop it replaces starts its accumulator at zero, so a block
     * of nothing returns zero rather than the level. */
    if (!n) return 0;

    for (;;) {
        switch (e->stage) {
        case ENV_IDLE:
            /* Every one of the n ticks would have returned 0 and written
             * nothing. IDLE is only left through fm1_env_gate. */
            return 0;

        case ENV_SUSTAIN:
            /* Re-read once instead of n times. The knob cannot move inside a
             * block -- SlewBlock runs in the prologue -- so the n
             * assignments are n copies of the same one, and SUSTAIN is left
             * only through fm1_env_gate. */
            e->level = e->sustain;
            return e->level;

        case ENV_HOLD: {
            /* `if (++e->held >= e->hold_len) e->stage = ENV_DECAY;` n times.
             * `left` is how many of those it takes to reach the handover --
             * at least one, because the counter is incremented before it is
             * tested, so a counter already at or past the end still spends a
             * sample noticing. */
            uint32_t left = e->held < e->hold_len ? e->hold_len - e->held : 1u;
            if (left > n) { e->held += n; return e->level; }
            e->held += left;
            e->stage = ENV_DECAY;
            n -= left;
            /* The sample that flipped the stage returned the HELD level, so
             * if that was the last one the block ends here with it. */
            if (!n) return e->level;
            break;
        }

        default: {
            /* ATTACK, DECAY, RELEASE: a curve, one sample at a time. The
             * stage may end part way through, which is what the loop above
             * is for -- an attack that arrives mid-block hands over to HOLD
             * or DECAY and the rest of the block is spent there, exactly as
             * the tick loop did. */
            uint8_t stage = e->stage;
            int32_t v;
            do {
                v = fm1_env_tick(e);
                n--;
            } while (n && e->stage == stage);
            if (!n) return v;
            break;
        }
        }
    }
}

#endif /* FM1_ENV_H */
