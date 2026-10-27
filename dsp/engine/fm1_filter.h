/* SPDX-License-Identifier: MIT
 *
 * The per-voice multimode filter.
 *
 * Two of these sit in every voice:
 *
 *     OSC -> F1 -> VCA -> [slot 1] -> [slot 2] -> F2 -> EQ -> pan
 *
 * A plain state-variable filter and nothing else. The comb and the resonator
 * used to be MODES here, on the measurement that the comb (8,468 cycles) is
 * cheaper than the SVF (10,004) so folding it in was free. The arithmetic
 * held; the structure did not. A resonator is not a filter type, and having
 * it in the mode list meant a voice could have a lowpass OR a comb and never
 * a lowpass THROUGH a comb. They live in the insert slots now (fm1_slot.h).
 *
 * The delay line went with them, so this struct lost 4 KiB -- and the slots
 * gained it back, two per voice instead of two filters per voice. Net zero,
 * and now the RAM is where the resonators actually are.
 *
 * All three slopes are trapezoidal now (fm1_tpt.h). Nothing here embeds a
 * Braids class any more; the header stays C++ only because it lives inside
 * namespace fm1.
 */
#ifndef FM1_FILTER_H
#define FM1_FILTER_H

#include "../shared/fm1_fixed.h"
#include "fm1_tpt.h"

/* The mode list and its names. Deliberately at global scope, not inside
 * namespace fm1: these are parameter VALUES, and they belong with the P_*
 * parameter indices in fm1_params.h, which are also global. Presets, tests
 * and probes name both in the same breath.
 *
 * They live in their own header because this one is C++ only while the
 * firmware's UI is C and has to put a mode name on the screen. */
#include "fm1_fmode.h"

/* Slope: FP_6 / FP_12 / FP_24. Its own header for the same reason, and
 * included HERE rather than lower down -- these are parameter values at
 * global scope, and inside `namespace fm1` they would become fm1::FP_24 and
 * stop matching the C mirror. */
#include "fm1_fpole.h"

namespace fm1 {

struct fm1_filter_t {
    uint8_t     mode;
    uint8_t     cut, res, mix;      /* raw 0..127, as the knobs read */
    /* The cutoff again, in 1/128 semitone -- what the filter is actually
     * tuned to. `cut` is this rounded down, kept for the screen, the patch
     * and the CC map. Two names for one value because they have different
     * audiences: the player reads 128 steps, the filter hears 16384. */
    int32_t     cut_p;
    uint8_t     poles;              /* FP_* -- 6, 12 or 24 dB per octave */
    int16_t     key;                /* the voice's pitch, 1/128 semitone */

    /* TRAPEZOIDAL, not Chamberlin. The Chamberlin SVF this used to hold is
     * only well behaved below about fs/6, so its tuning table clamped at
     * note 114 and the top twelve steps of the CUT knob did nothing at all:
     * measured at RES 0, the 12 dB lowpass stopped at a real 2974 Hz and the
     * 24 dB at 1909 Hz, while the panel read 8372 Hz. fm1_tpt.h has the
     * numbers and the reasoning. */
    fm1_tpt_t   t1;
    fm1_tpt_t   t2;                 /* the second pair, for 24 dB */
    fm1_tpt1_t  t0;                 /* one pole, for 6 dB */

    /* The 24 dB cascade's two derived constants, cached because they depend
     * only on RES and the derivation costs five integer square roots. A
     * modulated CUTOFF re-tunes every block and must not pay for them. */
    int32_t     casc_k;             /* Q12 damping for BOTH stages */
    int32_t     casc_g;             /* Q24 multiplier on g for BOTH stages */

    /* The output limiter's two cached constants (fm1_tpt.h). Derived from
     * RES, beside the cascade's, because the knee is 1/P(k) and P(k) is the
     * peak gain the resonance is asking the Q15 bus to carry. At RES 0 knee
     * is Q15_ONE and the limiter is the hard saturate it replaced, exactly. */
    int32_t     knee;               /* Q15 threshold */
    int32_t     knee_r;             /* 2^30 / (4*(Q15_ONE - knee)) */
};

/* How far past full scale the wet signal is carried before the limiter sees
 * it. Only the dry/wet blend needs a bound at all -- (w - x) * mix must stay
 * inside int32 -- and 32x full scale leaves (1048544 + 32768) * 127 = 1.37e8,
 * an order of magnitude inside it. Anything this clamp could touch is already
 * far above h = 2*Q15_ONE - knee and limits to Q15_ONE regardless, so the
 * bound is a guard on the arithmetic and never on the sound. */
#define FM1_FILTER_WMAX  (Q15_ONE << 5)



static inline void fm1_filter_apply_cut(fm1_filter_t *f);

/* --- parameter mapping -----------------------------------------------------
 *
 * CUT is an absolute cutoff in every mode now that the resonators have moved
 * to the insert slots: 0..127 read as a MIDI note. The SVF's frequency unit
 * is semitone<<7, the same unit Braids uses for pitch, so this is a shift.
 *
 * KEYTRACK is the one thing that bends it. At 0 the cutoff is fixed, which is
 * what you want when the filter is shaping a formant; at 127 it follows the
 * note one-for-one, which is what you want when it is part of the voice. The
 * useful settings are usually between, and there was no way to ask for any of
 * them before -- the knob did not exist.
 */
/* Is the two-pole pair being used as a 24 dB CASCADE right now?
 *
 * It matters because a cascade is tuned and damped differently from a single
 * section (fm1_tpt_cascade_g / _k), and t1 serves both roles. BAND PASS and
 * NOTCH always take t1 alone -- cascading a notch deepens it rather than
 * steepening it -- so detuning t1 by the cascade correction whenever SLOPE
 * happened to read 24 would move the band pass centre by a third of an
 * octave as a side effect of a knob that is not supposed to do that. The two
 * configurations coexist in the struct; only one is ever ticked. */
static inline int fm1_filter_cascade(const fm1_filter_t *f)
{
    return f->poles == FP_24 && (f->mode == F_LP || f->mode == F_HP);
}

static inline void fm1_filter_apply_cut(fm1_filter_t *f)
{
    int32_t hz = f->cut_p;
    int32_t g;

    if (hz < 0)         hz = 0;
    if (hz > 127 * 128) hz = 127 * 128;
    g = fm1_tpt_g(hz);

    if (fm1_filter_cascade(f)) {
        /* Both stages: same corner, same damping, both lifted off the stated
         * cutoff by the compensation. Clamped at the top of the table, which
         * is the rule FILTER.md 2.2 states -- there is nothing above 0.45 fs
         * to tune into. */
        int32_t gc = (int32_t)(((int64_t)g * f->casc_g) >> 24);
        if (gc > FM1_TPT_G_MAX) gc = FM1_TPT_G_MAX;
        fm1_tpt_set_g(&f->t1, gc);
        fm1_tpt_set_g(&f->t2, gc);
    } else {
        fm1_tpt_set_g(&f->t1, g);
        fm1_tpt_set_g(&f->t2, g);
    }
    fm1_tpt1_set_pitch(&f->t0, hz);
}

/* RES -> the damping of every stage, and the cascade's two constants.
 *
 * The second pair used to run at `res * 2 / 3`, a guess that left stage two
 * at Q = 2.02 with the knob at the top and the 24 dB peak six decibels above
 * the 12 dB one (+38.06 against +31.94). Two cascaded sections multiply their
 * peaks, so the derating has to carry a SQUARE ROOT of the peak gain, not a
 * fraction of the knob; fm1_tpt_cascade_k solves P(kc)^2 = P(k1) in closed
 * form and the derivation is written out there. Both stages then run at the
 * SAME kc -- equal stages are also what stops the signal between them being
 * louder than the signal out of the pair. */
static inline void fm1_filter_set_res_raw(fm1_filter_t *f, uint8_t res)
{
    int32_t k1 = fm1_tpt_res_k(res);

    /* From k1 at BOTH slopes, and that is the equal-peak identity in
     * fm1_tpt_cascade_k paying out: P(kc)^2 = P(k1), so the cascade overshoots
     * full scale by exactly the factor the single section does and wants
     * exactly the same knee. Using casc_k here would put the 24 dB knee a
     * square root too high and the two slopes would limit differently -- the
     * same fault, in the limiter, that the derating exists to remove in the
     * response. The resonant modes are the only ones with gain to spare:
     * F_BP is the normalised k*v1 tap and peaks at 1.000 by construction,
     * the notch is |1 - x^2| / ... and cannot exceed 1, and the one-pole has
     * no peak -- all three keep the plain saturate. */
    f->knee   = (f->mode == F_LP || f->mode == F_HP) && f->poles != FP_6
                ? fm1_tpt_knee(k1) : Q15_ONE;
    f->knee_r = fm1_tpt_knee_r(f->knee);

    if (fm1_filter_cascade(f)) {
        /* Five integer square roots and two reciprocals. Derived only when
         * the pair is actually a cascade, and only from here -- a modulated
         * CUTOFF goes through fm1_filter_apply_cut, which just reuses the
         * cached multiplier. fm1_filter_set_poles re-enters this path, so
         * crossing the SLOPE knob is what pays for it, not the audio loop. */
        f->casc_k = fm1_tpt_cascade_k(k1);
        f->casc_g = fm1_tpt_cascade_g(k1, f->casc_k);
        fm1_tpt_set_k(&f->t1, f->casc_k);
        fm1_tpt_set_k(&f->t2, f->casc_k);
    } else {
        f->casc_k = k1;
        f->casc_g = 1 << 24;        /* defined, but unused until SLOPE is 24 */
        fm1_tpt_set_k(&f->t1, k1);
        fm1_tpt_set_k(&f->t2, k1);
    }
    fm1_filter_apply_cut(f);        /* casc_g has moved; the tuning follows */
}

/* Push the tuning into both stages.
 *
 * There is no mode to push. A trapezoidal SVF computes all three responses
 * from the same two integrators, so LOWPASS, BANDPASS and HIGHPASS are a
 * choice made at the OUTPUT, per sample, not a state the filter is
 * configured into. That alone retires a whole bug: braids::Svf::Init() was a
 * factory reset rather than a state clear -- it put frequency back to about
 * 55 Hz, resonance to mid, and mode to BAND PASS -- and fm1_filter_set_poles
 * called it to clear svf2's integrators while restoring none of that. Asking
 * for 24 dB therefore cascaded the real filter into a band pass parked at
 * 55 Hz, and a 24 dB lowpass passed almost nothing.
 *
 * fm1_tpt_clear() clears state and ONLY state; the coefficients survive it.
 * The failure mode is gone by construction, not by remembering to undo it. */
static inline void fm1_filter_push(fm1_filter_t *f)
{
    /* set_res_raw ends in apply_cut: the cascade's g multiplier is a function
     * of RES, so the tuning cannot be pushed before the damping is known. */
    fm1_filter_set_res_raw(f, f->res);
}

static inline void fm1_filter_init(fm1_filter_t *f)
{
    f->mode = F_OFF;
    f->cut  = 64;
    f->cut_p = 64 << 7;
    f->res  = 0;
    f->mix  = 127;          /* fully wet; OFF is how you bypass */
    f->poles = FP_12;       /* what it was before the knob existed */
    f->key  = 60 * 128;
    fm1_tpt_init(&f->t1);
    fm1_tpt_init(&f->t2);
    fm1_tpt1_init(&f->t0);
    fm1_filter_push(f);
}

/* Reset the audio state without touching the settings. Called on a mode
 * change: the integrators hold a value that means nothing in the new mode,
 * and letting it out is a click. */
static inline void fm1_filter_reset(fm1_filter_t *f)
{
    fm1_tpt_clear(&f->t1);
    fm1_tpt_clear(&f->t2);
    fm1_tpt1_clear(&f->t0);
    fm1_filter_push(f);
}

static inline void fm1_filter_set_mode(fm1_filter_t *f, uint8_t mode)
{
    if (mode >= F_NMODES || mode == f->mode) return;
    f->mode = mode;
    /* State is per-algorithm and meaningless across a switch; resetting also
     * avoids a click from whatever the integrators were holding. The mode
     * itself goes in through fm1_filter_push, which reset calls -- it used to
     * be applied here, AFTER reset, and that ordering was the only reason the
     * 12 dB path survived Init() clobbering the mode. */
    fm1_filter_reset(f);
}

static inline void fm1_filter_set_poles(fm1_filter_t *f, uint8_t poles)
{
    if (poles >= FP_NPOLES || poles == f->poles) return;
    f->poles = poles;
    /* The one-pole's state means nothing at 12 or 24 dB and vice versa. */
    fm1_tpt1_clear(&f->t0);
    fm1_tpt_clear(&f->t2);
    /* The tuning is NOT already correct, which it used to be: a 24 dB cascade
     * tunes its stages above the stated corner and damps them differently, so
     * crossing this knob re-solves both stages. Without it SLOPE would leave
     * the cascade correction applied to a 12 dB filter, or missing from a
     * 24 dB one -- a third of an octave either way. */
    fm1_filter_push(f);
}

/* Cutoff in 1/128 SEMITONE -- the unit the pitch, the comb and the key all
 * speak. The coarse byte is kept beside it for the screen and the patch.
 *
 * This is what makes a MODULATED sweep smooth. braids::Svf has always
 * interpolated its frequency (Interpolate824 over lut_svf_cutoff), but it
 * only ever received `cut << 7` with cut an integer, so an LFO on the cutoff
 * moved in 128 semitone jumps however finely the filter could have been
 * tuned. The resolution was there the whole way down and the parameter
 * threw it away before it arrived. */
static inline void fm1_filter_set_cut_p(fm1_filter_t *f, int32_t pitch)
{
    if (pitch < 0)         pitch = 0;
    if (pitch > 127 * 128) pitch = 127 * 128;
    f->cut_p = pitch;
    f->cut   = (uint8_t)(pitch >> 7);
    fm1_filter_apply_cut(f);
}

static inline void fm1_filter_set_cut(fm1_filter_t *f, uint8_t cut)
{
    f->cut = cut;
    f->cut_p = (int32_t)cut << 7;
    fm1_filter_apply_cut(f);
}

/* GUARDED, because this is the dearest setter in the voice and the matrix
 * calls it unconditionally.
 *
 * At 24 dB fm1_filter_set_res_raw solves the cascade -- five integer square
 * roots and two reciprocals, measured at 3,970 instructions on pi32v2, or
 * 20,260 across three voices x two filters, 1.45% of a 256-frame block at
 * one instruction per cycle and about twice that on the device. A routed
 * RESONANCE row in fm1_drone.cc paid it EVERY BLOCK, including the blocks
 * where the LFO had not moved the value at all: a slow sine spends most of
 * its cycle on one byte.
 *
 * f->res is what the filter is tuned to, and the only writer of it is this
 * function (fm1_filter_init, _set_poles and _reset all re-solve from f->res
 * through fm1_filter_push, and none of them change it), so an equal value is
 * work already done. One compare instead of a solve.
 *
 * NOT in fm1_filter_set_res_raw, which must still run on its own terms:
 * fm1_filter_set_poles re-enters it with an UNCHANGED res precisely because
 * a cascade is damped differently from a single section. */
static inline void fm1_filter_set_res(fm1_filter_t *f, uint8_t res)
{
    if (res == f->res) return;
    f->res = res;
    fm1_filter_set_res_raw(f, res);
}

static inline void fm1_filter_set_mix(fm1_filter_t *f, uint8_t mix)
{
    f->mix = mix;
}

/* The voice's pitch. The filter does not track it -- the cutoff is absolute
 * -- but the slots do, so this is kept for symmetry and for anything later
 * that wants it. */
static inline void fm1_filter_set_key(fm1_filter_t *f, int16_t pitch)
{
    f->key = pitch;
}

/* --- audio ----------------------------------------------------------------- */

/* ALWAYS inlined, and that is a measured decision rather than a hint.
 *
 * At -Os the compiler declined: this is a switch over five modes and it
 * looked big, so it became a real call -- twice per sample per voice, each
 * one pushing and popping thirteen registers and re-dispatching the mode
 * through a jump table that cannot change inside a block. Four voices at
 * 256 frames is two thousand of those calls a block, before any filtering
 * happens.
 *
 * Inlined, the mode test folds into the loop the caller already has and
 * the registers stay where they are. */
__attribute__((always_inline))
static inline q15_t fm1_filter_tick(fm1_filter_t *f, q15_t x)
{
    int32_t w;

    switch (f->mode) {
    case F_OFF:
        return x;
    case F_NOTCH: {
        /* lp + hp, which is the notch by definition: everything the band
         * pass keeps is what the notch removes. Always 12 dB -- cascading a
         * notch deepens it rather than steepening it. */
        fm1_tpt_out_t o = fm1_tpt_tick(&f->t1, x);
        w = o.lp + o.hp;
        break;
    }
    case F_BP: {
        /* The NORMALISED tap, k*v1, not the raw v1 the struct also carries.
         * v1's peak magnitude is exactly Q, so taking it straight made
         * RESONANCE a 35 dB volume control on this mode -- -3.01 dB at RES 0
         * and +31.92 dB at RES 127 -- and guaranteed saturation downstream of
         * anyone who turned the knob up. k*v1 peaks at 1.000 at every
         * resonance (FILTER.md B2).
         *
         * Its own entry point, not a fourth member of fm1_tpt_out_t: this is
         * the only caller in the instrument that wants it, and the EQ, the
         * slot resonator and the rack's filters should not have to carry an
         * output in their signature to get one here. (It cost them nothing in
         * practice -- see fm1_tpt_tick_bpn, where that was measured.) */
        w = fm1_tpt_tick_bpn(&f->t1, x);
        break;
    }
    case F_LP: case F_HP:
        if (f->poles == FP_6) {
            /* One pole, same bilinear transform as the other two slopes.
             *
             * It used to be tuned from the CHAMBERLIN table, and it did not
             * agree with them: at CUT 120 it measured a real 15116 Hz where
             * 12 dB managed 2974 and 24 dB 1909. Three slopes, three
             * different filters -- so changing SLOPE moved the corner by an
             * octave and a half as a side effect, which is not what that
             * knob is for.
             *
             * The high pass is the input minus the low pass, which is exact
             * in this form. The rounding that the old one-pole needed -- an
             * arithmetic shift biased every step by half an LSB and the
             * integrator accumulated it into -37.6 dBFS of DC -- is handled
             * inside fm1_tpt1_lp for the same reason. */
            int32_t lp = fm1_tpt1_lp(&f->t0, x);
            w = (f->mode == F_LP) ? lp : ((int32_t)x - lp);
            break;
        }
        {
            /* 12 and 24 dB are the same stage, run once or twice. The
             * response is picked at the output rather than configured into
             * the filter, so a cascade is literally the same call again.
             *
             * The hand-off between the stages stays in the HOT domain -- Q15
             * scaled up by FM1_TPT_IN bits, clamped at the same 2^28 the
             * integrator states use. It used to go through
             * fm1_q31_to_q15_sat, which put a hard ceiling in the middle of a
             * loop carrying up to 32 dB of gain: any input above about
             * -32 dBFS clipped there, stage two then saw a flattened sine,
             * and the resonant peak FELL as the player played harder
             * (+38.06 dB at amplitude 200 against +14.48 at 8000 --
             * FILTER.md 4.6). Carrying the extra thirteen bits costs nothing
             * and removes the ceiling; it also drops the saturate that was
             * being done here per sample. */
            fm1_tpt_out_t o = fm1_tpt_tick_hot(&f->t1, x << FM1_TPT_IN);
            int32_t y = (f->mode == F_LP) ? o.lp : o.hp;
            if (f->poles == FP_24) {
                o = fm1_tpt_tick_hot(&f->t2, fm1_tpt_hot_clamp(y));
                y = (f->mode == F_LP) ? o.lp : o.hp;
            }
            w = fm1_tpt_cool(y);
        }
        break;
    default:
        return x;
    }

    /* ONE nonlinearity, and it is the LAST thing that happens.
     *
     * Every branch above now hands back a raw, unsaturated Q15-scaled value.
     * Each of them used to saturate first and the blend below then mixed dry
     * with an ALREADY-CLIPPED wet, so a MIX that would have brought the
     * result back inside full scale could not: at the owner's settings
     * (369 Hz, RES 83, 24 dB, MIX 100) the blend lands at 29167 -- comfortably
     * in range -- while carrying 11,921 LSB of damage done upstream of it by a
     * clip that the mix then made permanent. Saturating once, at the end, is
     * the only ordering in which MIX can do what it looks like it does. */
    if (w >  FM1_FILTER_WMAX) w =  FM1_FILTER_WMAX;
    if (w < -FM1_FILTER_WMAX) w = -FM1_FILTER_WMAX;
    if (f->mix < 127)
        w = (int32_t)x + (((w - (int32_t)x) * f->mix) >> 7);
    return fm1_tpt_limit(w, f->knee, f->knee_r);
}

}  // namespace fm1

#endif /* FM1_FILTER_H */
