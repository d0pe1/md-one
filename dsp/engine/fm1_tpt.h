/* SPDX-License-Identifier: MIT
 *
 * A trapezoidal (TPT / zero-delay-feedback) state-variable filter, integer.
 *
 * This exists because the Chamberlin SVF we shipped cannot reach the top of
 * its own knob. Measured on the host at RES 0, LOWPASS, with the panel
 * reading 8372 Hz at CUT 120:
 *
 *     slope      knob says     actually
 *     6 dB        8372 Hz      15116 Hz
 *     12 dB       8372 Hz       2974 Hz
 *     24 dB       8372 Hz       1909 Hz
 *
 * -- and above CUT 115 the output stopped changing at all, so the last
 * twelve steps of the knob did nothing. Three slopes, three different
 * answers, none of them the displayed one. The cause is structural and
 * fm1_svf_table.h already documented it: a Chamberlin SVF is only well
 * behaved below about fs/6, so the tuning table clamps at note 114 and the
 * filter rings instead of opening above it.
 *
 * The trapezoidal form is the bilinear transform of the analogue prototype.
 * Its frequency warping is exactly tan(pi fc / fs), so the coefficient grows
 * without bound towards Nyquist rather than the filter going unstable, and
 * the cutoff it is tuned to is the cutoff you get. At note 127 and 44.1 kHz
 * we are at 0.284 fs, which is not close to the edge.
 *
 * The algorithm is Andrew Simper's (Cytomic, "Solving the continuous SVF
 * equations using trapezoidal integration"), a published derivation that has
 * been reimplemented many times. This implementation is ours, written from
 * that published form. It deliberately shares no code with the GPL firmwares
 * in references/ that also use it: dsp/ is MIT and stays GPL-free
 * (docs/LICENSE_REGISTER.md).
 *
 * Q24 throughout for the coefficients, and that is forced rather than
 * chosen: a3 is g^2 * a1, and at the bottom of the range g is 0.00058, so at
 * Q12 or Q13 a3 rounds to zero and the filter stops integrating -- it holds
 * its last value for ever and becomes a latch rather than a filter.
 */
#ifndef FM1_TPT_H
#define FM1_TPT_H

#include "../shared/fm1_fixed.h"
#include "../shared/fm1_tpt_table.h"

/* The signal runs 3 bits hot inside the filter. A resonant peak rings well
 * above its input, and the integrator states carry the ringing, so the extra
 * bits are what keep a quiet input from quantising to nothing on the way
 * round the loop. Taken back out at the output. */
#define FM1_TPT_IN    3
#define FM1_TPT_SMAX  (1 << 28)     /* state clamp: 64-bit products stay exact */

typedef struct {
    int32_t a1, a2, a3;     /* Q24, solved once per block */
    int32_t k;              /* damping, Q12: 1/Q */
    int32_t g;              /* tan(pi fc/fs), Q24 -- what a1..a3 were solved from */
    int32_t s1, s2;         /* the two integrators */

    /* DIRT. The soft ceiling on the resonating state, in hot units, and its
     * reciprocal. ZERO MEANS OFF and is checked first, so an untouched
     * filter is bit-identical to the one that shipped -- which is what keeps
     * every RES 0 claim (A1..A14, FILTER.md) true without re-measuring.
     *
     * WHY HERE AND NOT IN THE FEEDBACK PATH. This is a ZDF/TPT filter: a1,
     * a2 and a3 are solved once per block, so the resonance feedback has
     * already been resolved ALGEBRAICALLY and there is no k*v1 multiply in
     * the sample loop to wrap a saturator around. That solve is exactly what
     * makes the filter unconditionally stable, exactly tuned -- and sterile.
     *
     * s1 IS the resonating element, so that is where the nonlinearity goes,
     * and there is already one there: the FM1_TPT_SMAX clamp below. It has
     * simply never fired. The largest integrator excursion ever measured is
     * 1,171,922 against a clamp at 268,435,456 -- 0.004 of it, 240x out of
     * reach. The dirt is not a new mechanism; it is that clamp brought into
     * range and given a curve. */
    int32_t dirt;           /* hot-unit threshold, 0 = off */
    float   dirt_r;         /* 1/dirt, so the sample loop never divides */
} fm1_tpt_t;

/* HOW HARD, 0..127, as a knob would read it.
 *
 * The threshold falls geometrically from "never fires" to well inside what
 * the resonance actually produces, because what a player hears is the RATIO
 * of the peak to the ceiling, and a linear ceiling would do nothing at all
 * for the first half of the knob and everything in the last eighth.
 *
 * The top of the range is deliberately BELOW the measured 1,171,922
 * excursion: at full drive the resonance is working against the ceiling the
 * whole time, which is the point. The bottom is above it, so the first
 * clicks of the knob are audible without being a cliff. */
static inline void fm1_tpt_set_dirt(fm1_tpt_t *t, int amount)
{
    int32_t thr;
    int i;

    if (amount <= 0) { t->dirt = 0; t->dirt_r = 0.0f; return; }
    if (amount > 127) amount = 127;

    /* 8,388,608 down to about 149,000 across the knob -- a factor of 56,
     * geometric at 248/256 a step. Both ends were found by measurement, and
     * both were wrong first:
     *
     *   TOO SHALLOW. The first version decremented by `thr >> 6`, which
     *   compounds to (63/64)^127 -- a factor of 7, not the 64 intended. The
     *   ceiling never came within reach of the state at any setting a player
     *   would use, and the probe measured dirt 110 producing LESS third
     *   harmonic than clean. A range that does not reach the signal is a
     *   knob that does nothing.
     *
     *   TOO DEEP. The second fell by a factor of 446, which put the ceiling
     *   so far under the resonance that at dirt 100 the peak measured
     *   -6.15 dB at playing level -- below unity, i.e. the resonance did not
     *   survive being played. That is FILTER.md gap 3's failure wearing a
     *   nicer curve, and it is not what a RESONANT filter with dirt on it is
     *   supposed to do.
     *
     * The top sits above the largest integrator excursion ever measured
     * (1,171,922, FILTER.md) so the first clicks of the knob are genuinely
     * nothing; the bottom sits inside the resonance without swallowing it.
     * Integer-only, so the mapping is reproducible from the source. */
    thr = 8388608;
    for (i = 0; i < amount; i++)
        thr = (int32_t)(((int64_t)thr * 248) >> 8);
    if (thr < 4096) thr = 4096;

    t->dirt   = thr;
    t->dirt_r = 1.0f / (float)thr;
}

/* THE CURVE. Odd-symmetric cubic -- the same shape fm1_saturate uses on the
 * voice bus, for the same reason: odd symmetry means third and fifth
 * harmonics and NO second, hence no DC.
 *
 * DC IS NOT A COSMETIC CONCERN HERE. This runs inside a feedback loop, and
 * a lowpass passes DC: an asymmetric curve would inject an offset that the
 * integrator then accumulates every pass, which is docs/BUG_FAMILIES.md item 10 wearing
 * a different hat. Asymmetry is how you get the even harmonics that read as
 * "warm" rather than "fuzzy", and it is a thing to add LATER, outside the
 * loop, where it cannot integrate.
 *
 * IN FLOAT, AND THAT IS THE POINT. A cubic in the hot fixed-point domain
 * needs x^3 at 28 bits, which is a 64-bit product and a shift whose rounding
 * lands inside a feedback loop -- the exact arithmetic that gave this engine
 * a reverb impulse that got LOUDER. The FPU has been enabled in both build.py
 * and dsp/target/check.sh since 2026-12-02 and has never executed one
 * instruction; this is the case that earns it, because 24 bits of mantissa
 * follow the ringing down instead of sitting on a fixed LSB floor.
 *
 * NO DENORMAL EXPOSURE, deliberately. The STATE stays int32 and only the
 * curve is float, so nothing float-valued survives from one sample to the
 * next and a decaying tail cannot walk into the denormal range. That is the
 * one real unknown about this FPU (R'LYEH's fm_flush exists because of it),
 * and the hybrid sidesteps it rather than betting on it. */
static inline int32_t fm1_tpt_dirty(int32_t x, int32_t thr, float thr_r)
{
    float u = (float)x * thr_r;

    /* u - u^3/3, NOT the (3u - u^3)/2 that fm1_saturate uses.
     *
     * THE SLOPE AT THE ORIGIN HAS TO BE EXACTLY 1, and this is the thing the
     * first version of this function got wrong. fm1_saturate's curve has a
     * slope of 1.5 at zero -- deliberately, because on the voice bus that
     * reads as gain rather than as "a gate opening onto distortion". INSIDE
     * A FEEDBACK LOOP a small-signal gain of 1.5 on the resonating state is
     * not a flavour, it is a 3.5 dB change in LOOP GAIN: the probe measured
     * the resonant peak at 2.83 dB clean and 38.27 dB dirty AT THE SAME
     * QUIET LEVEL, and an impulse at full resonance rang for ever at full
     * scale. Turning up DIRT was turning up RESONANCE.
     *
     * u - u^3/3 has f(0)=0, f'(0)=1, f'(1)=0 and saturates at 2/3. So a
     * quiet signal passes through EXACTLY as it did clean -- the knob does
     * nothing until the resonance is big enough to lean on the ceiling,
     * which is precisely the level dependence that makes it playable. */
    if (u >=  1.0f) return  (int32_t)(0.666666667f * (float)thr);
    if (u <= -1.0f) return -(int32_t)(0.666666667f * (float)thr);

    {
        /* ROUNDED, NOT TRUNCATED, and this is gotcha 10 arriving on
         * schedule. A C cast truncates toward zero, which inside a feedback
         * loop is an energy SINK -- it takes a fraction of an LSB out of the
         * ringing on every single pass, and the probe saw it as 30 LSB of
         * drift from clean on a signal nowhere near the ceiling. Rounding to
         * nearest is unbiased. It is the choice that can grow a limit cycle
         * instead, which is why test 5 of the probe watches the tail three
         * seconds after an impulse at full resonance and full dirt. */
        const float y = (u - (u * u * u) * 0.333333333f) * (float)thr;
        return (int32_t)(y >= 0.0f ? y + 0.5f : y - 0.5f);
    }
}

static inline void fm1_tpt_clear(fm1_tpt_t *t) { t->s1 = t->s2 = 0; }

/* Integer square root, 32 restoring steps: sqrt(v) for any v that fits in 64
 * bits, result rounded DOWN. Block rate only -- nothing in the sample loop
 * calls this. It exists because the cascade derivations below are closed-form
 * expressions in sqrt() and dsp/ has no libm and no float. */
static inline uint32_t fm1_tpt_isqrt(uint64_t v)
{
    uint64_t rem = 0, root = 0;
    int i;

    for (i = 0; i < 32; i++) {
        root <<= 1;
        rem = (rem << 2) | ((v >> 62) & 3u);
        v <<= 2;
        if (root < rem) { rem -= root | 1; root += 2; }
    }
    return (uint32_t)(root >> 1);
}

/* (1 << 48) / den, for den >= (1 << 24).
 *
 * Our own long division. The firmware links no compiler runtime and
 * dsp/target/check.sh bans __udivdi3 by name, so the alternative to writing
 * this is not a slower divide, it is a link error.
 *
 * A bit-by-bit division of 1 << 48 spends its first twenty-four steps merely
 * doubling the remainder -- den is at least 1 << 24, so no quotient bit can
 * be set before then -- so those steps are skipped by starting at 1 << 24.
 * Twenty-five iterations remain, run once per filter per block.
 */
static inline int32_t fm1_tpt_recip(uint32_t den)
{
    uint32_t q = 0, r = 1u << 24;
    int i;

    for (i = 24; i >= 0; i--) {
        if (r >= den) { r -= den; q |= 1u << i; }
        r <<= 1;                /* r < den here */
    }
    return (int32_t)q;
}
/* The invariant that actually holds (FILTER.md 5, gap 7): den is NOT bounded
 * by 1 << 27. Over the whole cutoff x resonance grid it reaches 835,388,569
 * ~= 2^29.64, and the cascade compensation below calls it with den as low as
 * 2^23.4. Both ends are safe -- the quotient needs at most bits 24..0, which
 * is exactly what the loop produces -- but the margin is ONE bit, not four.
 * Anything that wants to shorten this loop has to re-derive that bound. */

/* HOW FAR THE TUNING TABLE IS OFFSET FROM A MIDI NOTE.
 *
 * Knob position p is tuned to note p + 8, so a fully open lowpass lands at
 * 19912 Hz instead of 12543 -- a four-pole whose highest corner is inside
 * the audio band cannot get out of the way, and measured fully open it was
 * 5.9 dB down at 12.5 kHz and 20.3 dB down at 16 kHz. The offset lives in
 * the TABLE (scripts/gen_tpt_table.py), so nothing in the signal path knows
 * about it; this constant exists only so the SCREEN can print the frequency
 * the filter is actually tuned to. */
#define FM1_TPT_CUT_OFFSET 8

/* The top of the tuning table, and therefore the highest g this filter is
 * allowed to be tuned to. FILTER.md 2.2's clamp rule: the 24 dB cascade tunes
 * its stages ABOVE the stated corner, and near the top of the knob there is
 * no table left to tune into -- compensate where the table reaches, clamp
 * where it does not. The clamp costs the cascade's corner accuracy over the
 * last few knob positions, where the filter is already transparent across the
 * audio band (2.5) and the corner has stopped being audible. */
#define FM1_TPT_G_MAX  (fm1_tpt_g24[128])

/* tan(pi fc / fs) for a cutoff in 1/128 semitone, Q24, interpolated within
 * the semitone so a modulated sweep is smooth rather than stepping. */
static inline int32_t fm1_tpt_g(int32_t pitch)
{
    int32_t i, frac, g;

    if (pitch < 0)         pitch = 0;
    if (pitch > 127 * 128) pitch = 127 * 128;
    i    = pitch >> 7;
    frac = pitch & 127;
    g    = fm1_tpt_g24[i];
    if (frac)
        g += (int32_t)((((int64_t)fm1_tpt_g24[i + 1] - g) * frac) >> 7);
    return g;
}

/* Solve the loop for the tuning currently held.
 *
 * BOTH setters below end here, and that is the point: a1, a2 and a3 depend
 * on the cutoff AND on the damping, so a set_res that only stored k would
 * leave the coefficients describing the old resonance until something else
 * happened to retune. That is exactly how it was first written, and
 * test_mix's clipping case caught it immediately -- two bandpasses at RES
 * 127 in series could not drive a channel to full scale, because neither of
 * them had ever been told.
 *
 * Everything here is block rate. The sample loop below does nothing but
 * multiply and add. */
static inline void fm1_tpt_solve(fm1_tpt_t *t)
{
    int32_t g = t->g;
    uint32_t den;

    /* den = (1 + g*(g + k)) in Q24. k is Q12, so it is lifted to Q24 to meet
     * g; the product is Q48 and comes back down. */
    den = (uint32_t)((1 << 24) +
                     (int32_t)(((int64_t)g * ((int64_t)g + ((int64_t)t->k << 12))) >> 24));
    t->a1 = fm1_tpt_recip(den);
    t->a2 = (int32_t)(((int64_t)t->a1 * g) >> 24);
    t->a3 = (int32_t)(((int64_t)t->a2 * g) >> 24);
}

/* RESONANCE -> damping. k is 1/Q, so it runs the other way from the knob.
 *
 * The bottom is BUTTERWORTH, k = sqrt(2), Q = 0.707 -- not the k = 2.0,
 * Q = 0.5 it started at. That matters for a reason beyond taste: a
 * Butterworth two-pole is maximally flat and its -3 dB point lands exactly
 * on the cutoff it is tuned to, so at RES 0 the 12 dB slope now agrees with
 * the 6 dB one instead of cornering a third of an octave lower. Q = 0.5 is
 * over-damped; it reads as a filter that is slightly shut even when the
 * resonance knob is all the way down.
 *
 * The top stops at 0.025 (Q = 40) rather than 0: at k = 0 the loss term
 * vanishes and the filter stops being a filter and becomes a sine
 * oscillator. */
static inline int32_t fm1_tpt_res_k(uint8_t res)
{
    if (res > 127) res = 127;
    return 5793 - ((int32_t)res * 5691) / 127;      /* Q12: 1.414 .. 0.025 */
}

static inline void fm1_tpt_set_k(fm1_tpt_t *t, int32_t k)
{
    if (k < 102)  k = 102;              /* the floor that keeps it a filter */
    if (k > 8192) k = 8192;
    t->k = k;
    fm1_tpt_solve(t);
}

static inline void fm1_tpt_set_res(fm1_tpt_t *t, uint8_t res)
{
    t->k = fm1_tpt_res_k(res);
    fm1_tpt_solve(t);
}

/* Tune from a RAW g rather than from a pitch. The cascade compensation below
 * is a multiply on g, and g = tan(pi fc/fs) is not linear in pitch, so there
 * is no pitch offset that expresses it -- at knob 60 the same correction is
 * 3.85 semitones and at knob 108 it is 3.36. In the warped domain it is one
 * exact constant at every cutoff, which is the whole reason this entry point
 * exists. */
static inline void fm1_tpt_set_g(fm1_tpt_t *t, int32_t g)
{
    if (g < 1)                    g = 1;
    if (g > FM1_TPT_G_MAX)        g = FM1_TPT_G_MAX;
    t->g = g;
    fm1_tpt_solve(t);
}

/* CUTOFF KNOB POSITION, in 1/128 of a step -- NOT a MIDI pitch.
 *
 * The two units are a semitone apart eight times over and nothing in the
 * types says so, which is exactly how this went wrong: position p is tuned to
 * note p + FM1_TPT_CUT_OFFSET, so a caller that hands this a note is a minor
 * sixth sharp and nothing complains. Every caller is in one of two camps --
 *
 *   KNOB POSITION, and belongs here: fm1_filter_apply_cut (CUT), fm1_eq's
 *   three band frequencies, fx_lphp_apply_cut (the rack's P1), every _init.
 *
 *   TRUE MIDI PITCH, and belongs in fm1_tpt_set_note below: SL_RESO, which
 *   tracks the voice's key. That one was passing a raw pitch to THIS entry
 *   point and was measured 8.00 semitones sharp at every note over five
 *   octaves (COMB.md 7 gap 4). The fix is not a subtraction at the call site
 *   -- a subtraction is a thing the NEXT caller forgets in the same way --
 *   it is that the two domains now have two names and a caller has to say
 *   which one it is in.
 *
 * Within the semitone it interpolates, so a modulated sweep is smooth rather
 * than stepping a semitone at a time. */
static inline void fm1_tpt_set_pitch(fm1_tpt_t *t, int32_t pitch)
{
    if (pitch < 0)         pitch = 0;
    if (pitch > 127 * 128) pitch = 127 * 128;
    t->g = fm1_tpt_g(pitch);
    fm1_tpt_solve(t);
}

/* The same tuning asked for in MIDI PITCH, 1/128 semitone -- the unit the
 * oscillator, the comb and the voice's key all speak. Use this wherever the
 * number came from a NOTE rather than from a cutoff knob; the offset the
 * table carries is applied here, once, instead of at each call site.
 *
 * Below note 8 the knob has nowhere to go and set_pitch clamps to position 0,
 * which is 13 Hz -- below the fundamental of anything the instrument plays
 * and well below where a resonator is a pitch rather than a rumble. */
static inline int32_t fm1_tpt_cut_of_note(int32_t note_p)
{
    return note_p - FM1_TPT_CUT_OFFSET * 128;
}

static inline void fm1_tpt_set_note(fm1_tpt_t *t, int32_t note_p)
{
    fm1_tpt_set_pitch(t, fm1_tpt_cut_of_note(note_p));
}

static inline void fm1_tpt_init(fm1_tpt_t *t)
{
    t->s1 = t->s2 = 0;
    t->k  = 8192;                       /* Q = 0.5, no peak */
    /* CLEAN BY DEFAULT, set explicitly rather than left to whatever memory
     * the struct landed on. Every filter in the instrument -- the two per
     * voice, the slot resonators, the three EQ bands, the rack -- runs the
     * shipped code path until something turns this up. */
    t->dirt   = 0;
    t->dirt_r = 0.0f;
    fm1_tpt_set_pitch(t, 64 * 128);     /* a defined corner, not zeroed coefficients */
}

/* --- the 24 dB cascade: damping and tuning of the two identical stages -----
 *
 * Both of these are closed-form and both are derived here rather than fitted,
 * because the two numbers they replaced (`res * 2 / 3` and "no correction at
 * all") were each wrong by an amount a player can hear.
 *
 * Write the analogue two-pole lowpass magnitude at the warped ratio x:
 *
 *     |H(x)|^2 = 1 / (1 + (k^2 - 2) x^2 + x^4)
 *
 * so at the corner (x = 1) it is 1/k^2, and its peak -- for k < sqrt(2) -- is
 *
 *     P(k) = 1 / sqrt(k^2 - k^4/4)        at  x = sqrt(1 - k^2/2)
 *
 * ---- 1. the damping, fm1_tpt_cascade_k -----------------------------------
 *
 * Two IDENTICAL stages multiply their peaks, so the cascade peaks at P(kc)^2.
 * Equal peak gain at both slopes (FILTER.md Q3) is therefore exactly
 *
 *     P(kc)^2 = P(k1)
 *
 * With D(u) = u - u^2/4 and u = k^2 that is D(uc) = sqrt(D(u1)), whose
 * resonant root is
 *
 *     uc = 2 - 2 sqrt(1 - S),   S = sqrt(D(u1))
 *        = 2S / (1 + sqrt(1 - S))        <- the form used, no cancellation
 *
 * At RES 0 it returns k itself (two Butterworths still peak at 1.000); at RES
 * 127 it returns Q = 6.32, where `res * 2 / 3` left Q = 2.02 and six decibels
 * of overshoot. The derating is NOT a constant ratio and could not be: it has
 * to carry a square root of the peak, not of the Q.
 *
 * ---- 2. the tuning, fm1_tpt_cascade_g ------------------------------------
 *
 * One criterion, applied at every resonance: THE CASCADE HAS THE SAME GAIN AT
 * THE STATED CORNER AS THE SINGLE STAGE DOES. That is what "SLOPE changes
 * steepness and nothing else" means, and it collapses to both of the numbers
 * FILTER.md asks for:
 *
 *   - at RES 0 the single stage is -3.01 dB at fc, so the cascade must be too
 *     -> stages tuned 1.2465x high, FILTER.md 2.2's (sqrt(2)-1)^(-1/4);
 *   - at RES 127 the single stage is AT ITS PEAK at fc, so the cascade must
 *     be too -> the peak lands on fc and A8's +-5 % holds. A fixed 1.2465
 *     would have put the 24 dB peak a major third above the 12 dB one, which
 *     is the same fault the compensation exists to remove.
 *
 * Solving |Hc(x)|^4 = |H1(1)|^2 for x = 1/comp, with a = k1^2 and b = kc^2:
 *
 *     y = x^2 = [ (2 - b) + sqrt(D) ] / 2,    D = (2-b)^2 - 4 + 4 sqrt(a)
 *
 * and D cancels catastrophically in that form, so substitute the equal-peak
 * relation above (b - b^2/4 = sqrt(a - a^2/4)) to get the exact equivalent
 *
 *     D = a^(3/2) / (1 + sqrt(1 - a/4))
 *
 * which has no subtraction of near-equal terms anywhere. comp = 1/sqrt(y).
 *
 * Both are checked against double precision over all 128 knob positions:
 * worst error 0.11 % on kc (0.01 dB of peak) and 0.02 % on comp. */
static inline int32_t fm1_tpt_cascade_k(int32_t k1)
{
    int32_t a = k1 * k1;                                        /* Q24: u1 */
    int32_t d = a - (int32_t)(((int64_t)a * a) >> 26);          /* Q24: D(u1) */
    int32_t s = (int32_t)fm1_tpt_isqrt((uint64_t)d << 24);      /* Q24: S */
    int32_t t = (int32_t)fm1_tpt_isqrt((uint64_t)((1 << 24) - s) << 24);
    int32_t u = (int32_t)(((int64_t)(2 * s) *
                           fm1_tpt_recip((uint32_t)((1 << 24) + t))) >> 24);
    return (int32_t)fm1_tpt_isqrt((uint64_t)u);                 /* Q12: kc */
}

static inline int32_t fm1_tpt_cascade_g(int32_t k1, int32_t kc)
{
    int32_t a = k1 * k1;                                        /* Q24 */
    int32_t b = kc * kc;                                        /* Q24 */
    int32_t r = (int32_t)fm1_tpt_isqrt((uint64_t)((1 << 24) - (a >> 2)) << 24);
    int64_t a3 = ((int64_t)a * k1) >> 12;                       /* Q24: a^(3/2) */
    int32_t d  = (int32_t)((a3 * fm1_tpt_recip((uint32_t)((1 << 24) + r))) >> 24);
    int32_t sd = (int32_t)fm1_tpt_isqrt((uint64_t)d << 24);     /* Q24 */
    int32_t y  = ((2 << 24) - b + sd) >> 1;                     /* Q24 */
    int32_t x  = (int32_t)fm1_tpt_isqrt((uint64_t)y << 24);     /* Q24 */
    return fm1_tpt_recip((uint32_t)x);                          /* Q24: comp */
}

/* --- the output limiter, and the arithmetic that forces one ---------------
 *
 * THE REPORT: "resonance on the filters starts to crackle once above ~35,
 * like resonance specifically makes it stronger... little sharp artifacts in
 * the higher frequencies". Measured, with a full-scale 55 Hz saw whose
 * harmonics ALL sit below a 369 Hz corner, so that any energy at 1.1-5.5 kHz
 * is energy the filter MADE:
 *
 *     RES    0     30     35     60     83    127     (24 dB, full scale)
 *          -107   -41    -41    -39    -33    -11  dB below the fundamental
 *
 * At half scale -- which is what every test in the tree drove at -- the same
 * grid reads -99 dB or better everywhere below RES 127, which is why nothing
 * caught it.
 *
 * It is NOT the state clamp and NOT the hot hand-off. Instrumented over the
 * whole grid, FM1_TPT_SMAX and fm1_tpt_hot_clamp fire ZERO times; the largest
 * integrator excursion ever seen is 1,171,922, which is 0.004 of the clamp.
 * It is not the cascade either: the 12 dB slope, which has no inter-stage at
 * all, splatters identically, and re-running the owner's settings through the
 * OLD Q15 inter-stage requantisation gives 10.09 % clipped samples against the
 * hot hand-off's 10.50 %. This predates the cascade work.
 *
 * What it is: a resonant lowpass has gain. P(k) = 1/sqrt(k^2 - k^4/4) is 2.04
 * at RES 83, and the voice bus is Q15 and the oscillator uses all of it, so
 * the filter's own peak lifts a full-scale input to 1.465x full scale and the
 * Q15 exit HARD-clipped it -- 4,609 samples a second at the owner's settings,
 * a corner in the waveform each time, and a corner is broadband.
 *
 * THE ARITHMETIC, since it decides the shape of the fix. The output of this
 * block is Q15 because the voice bus is Q15 (fm1_drone.cc casts it back to
 * q15_t two statements later), and the passband must be unity to 0.10 dB
 * (FILTER.md A1) at FULL drive. A limiter that is EXACTLY transparent up to
 * full scale and bounded at full scale must drop from slope 1 to slope <= 0
 * at the rail -- that IS a hard clip, and no word length removes it. The only
 * way to buy a smooth ceiling is to start bending BELOW the rail, and the only
 * budget for that is the headroom the resonance is itself consuming. So the
 * knee is placed exactly there:
 *
 *     t = Q15_ONE * sqrt(D),   D = k^2 - k^4/4,   i.e. t = Q15_ONE / P(k)
 *
 * -- the largest input that the filter's own peak can still deliver inside
 * full scale. At RES 0, P = 1 and t = Q15_ONE: the knee vanishes and this is
 * BIT-IDENTICAL to the fm1_q31_to_q15_sat it replaced, which is what keeps
 * A1, A2, A3, A5, A6, A7, A11 and A14 -- all RES 0 claims -- untouched. The
 * knee only ever opens as RES opens it.
 *
 * For the 24 dB cascade the threshold is the SAME number, and that is the
 * equal-peak identity fm1_tpt_cascade_k is built on paying out: P(kc)^2 =
 * P(k1), so both slopes overshoot by the same factor and want the same knee.
 * Derived from k1, the UNCASCADED damping, at both slopes.
 *
 * FLOORED, and the floor is the one number here that was chosen by
 * measurement rather than derived. 1/P keeps falling -- 0.49 at RES 83, 0.025
 * at RES 127 -- and a threshold that low is no longer a limiter, it is a
 * compressor: with the floor at fm1_soft_clip's own 16384 the HALF-SCALE
 * RES 83 case, which the unfixed filter passed at -101 dB, came back at
 * -55 dB. That is trading one artefact for another, and the half-scale case
 * is the one a player is in most of the time. 3/4 of full scale is where the
 * Q15 bus has 2.5 dB of headroom left, which is the last point at which
 * bending the signal is cheaper than clipping it; above RES ~56 the knee
 * sits there and the limiter stops following the resonance down.
 *
 * THE CURVE IS C1 EVERYWHERE, which is the whole point. Where the old exit
 * went from slope 1 to slope 0 between two adjacent samples, this never
 * changes slope discontinuously at all -- not at the knee, and not where it
 * meets its own flat top.
 *
 * Its slope falls as (1 - s)^2 across the knee rather than linearly, and that
 * is not decoration. A LINEAR slope fall is the quadratic fm1_soft_clip uses,
 * and it spends its whole soft range reaching the ceiling: the area under the
 * slope fixes h at 2*Q15_ONE - t, which with the 3/4 floor is only +1.96 dB
 * of soft range -- less than the +3.32 dB the owner's own settings overshoot
 * by, so the waveform still flat-topped and the measurement only moved from
 * -33 dB to -39. Dropping the slope as (1 - s)^2 puts a third of the area in
 * the same interval, so h = t + 3*(Q15_ONE - t) and the soft range is
 * +3.51 dB for the same ceiling and the same threshold. That covers the case
 * the report was actually about, with both ends still C1.
 *
 *     y = t + d*(1 - s + s^2/3),   d = |x| - t,   s = d / (h - t)
 *
 * at s = 1 that is t + (h - t)/3 = Q15_ONE, exactly. */

#define FM1_TPT_KNEE_MIN  ((3 * Q15_ONE) / 4)   /* 24575: 2.5 dB of headroom */

/* The knee threshold for a two-pole section at damping k (Q12), in Q15.
 * Block rate: one integer square root, alongside the five the cascade already
 * costs. k >= sqrt(2) has no resonant peak at all and returns Q15_ONE. */
static inline int32_t fm1_tpt_knee(int32_t k)
{
    int32_t a = k * k;                                          /* Q24: u */
    int32_t d, s;

    if (a >= (2 << 24)) return Q15_ONE;         /* k >= sqrt(2): no peak */
    d = a - (int32_t)(((int64_t)a * a) >> 26);                  /* Q24: D(u) */
    if (d <= 0) return FM1_TPT_KNEE_MIN;
    s = (int32_t)fm1_tpt_isqrt((uint64_t)d << 24);              /* Q24: sqrt D */
    d = (int32_t)(((int64_t)Q15_ONE * s) >> 24);
    return d < FM1_TPT_KNEE_MIN ? FM1_TPT_KNEE_MIN : d;
}

/* The knee's one reciprocal, 2^30 / (h - t) with h - t = 3*(Q15_ONE - t),
 * rounded. Block rate, and a 32-BIT divide -- the ban is on 64-bit division
 * (fm1_fixed.h), which this is not, and fm1_tpt_res_k above already divides
 * by 127 the same way. Returns 0 for the degenerate t == Q15_ONE, where no
 * knee exists and nothing reads it. */
static inline int32_t fm1_tpt_knee_r(int32_t t)
{
    uint32_t w = 3u * (uint32_t)(Q15_ONE - t);

    if (!w) return 0;
    return (int32_t)(((1u << 30) + w / 2u) / w);
}

/* The exit. One nonlinearity, applied once, after the dry/wet mix.
 *
 * t == Q15_ONE short-circuits to the plain saturate rather than falling
 * through the knee arithmetic, and that is deliberate rather than an
 * optimisation: it makes "RES 0 is bit-identical to before" a property
 * anybody can read off the first line, including the asymmetric -32768 rail
 * that fm1_q31_to_q15_sat has always used. Once a knee exists the negative
 * rail is -Q15_ONE instead, so the curve meets its own flat section without a
 * one-LSB step -- the same choice, for the same reason, as fm1_soft_clip. */
static inline q15_t fm1_tpt_limit(int32_t x, int32_t t, int32_t r)
{
    int32_t a, d, s, p, q, y;

    if (t >= Q15_ONE) return fm1_q31_to_q15_sat(x);
    a = x < 0 ? -x : x;
    if (a <= t) return (q15_t)x;
    if (a >= 3 * Q15_ONE - 2 * t)       /* h = t + 3*(Q15_ONE - t) */
        return (q15_t)(x < 0 ? -Q15_ONE : Q15_ONE);
    /* ROUNDED at every step, not truncated -- the usual reason, that a floor
     * biases every sample one way.
     *
     * It does NOT make the staircase monotonic, and that was checked rather
     * than assumed. Across the knee the curve rises by (Q15_ONE - t) over
     * three times that in d, so two steps in three are flat and the slope
     * reaches zero at h; half an LSB of evaluation error is then enough to
     * step BACKWARDS, and with rounding in place 1,381 of the knee's 24,576
     * steps still do, each by exactly one count. Rounding is here for the
     * bias, not for the monotonicity -- nothing cheap fixes the second.
     *
     * What settles whether it matters is measuring the SAME curve evaluated
     * in double against this one, through the whole filter: 1.1-5.5 kHz and
     * 5.5-15 kHz splatter agree to 0.03 dB at every resonance and both mix
     * settings. The 1 LSB is two decades below the thing being fixed, and
     * buying exact monotonicity costs an int64 x int64 multiply per sample
     * (y = t + N(d)*R >> 49 with N exact) for no measurable return. Recorded
     * so the next person does not re-derive it. */
    d = a - t;                                          /* <= 3*(Q15_ONE - t) */
    s = (int32_t)(((int64_t)d * r + (1 << 14)) >> 15);  /* Q15: d / (h - t) */
    p = (int32_t)(((int64_t)d * s + (1 << 14)) >> 15);  /* d * s */
    q = (int32_t)(((int64_t)p * s + (1 << 14)) >> 15);  /* d * s^2 */
    /* 21846/65536 is 1/3 to 1.5e-5 -- a multiply rather than a divide, so no
     * question of what the target does with an integer division here. */
    y = t + d - p + (int32_t)(((int64_t)q * 21846 + (1 << 15)) >> 16);
    if (y > Q15_ONE) y = Q15_ONE;       /* only reachable at the very top */
    return (q15_t)(x < 0 ? -y : y);
}

/* One sample. `in` is Q15; the three outputs come back Q15.
 *
 * The trapezoidal update solves the zero-delay feedback loop directly rather
 * than iterating it, which is the whole point of the form: no unit delay in
 * the feedback path, so the tuning does not drift with frequency and the
 * filter stays stable where a Chamberlin falls apart. */
typedef struct {
    int32_t lp, bp, hp;
} fm1_tpt_out_t;

/* THE TWO QUANTISERS, and why the two integrators do not get the same one.
 *
 * This is the fix for FILTER.md 4.5, the non-decaying 5 LSB (12 dB) / 10 LSB
 * (24 dB) residual still present four seconds after an impulse at RES 127,
 * against a 7.7 ms natural ring. Measured with the states printed, it is a
 * genuine oscillation -- 3,394 zero crossings a second, sitting on the
 * resonant frequency -- which is why it reads as a whistle rather than as an
 * offset.
 *
 * Round-to-nearest is not a PASSIVE quantiser: |Q(v)| can exceed |v|, so a
 * loop running at Q = 40 can be handed back slightly more than it put in and
 * half an LSB of rounding noise sustains for ever. Truncation toward zero is
 * passive -- |Q(v)| <= |v| unconditionally -- so a lossy loop strictly loses
 * energy and reaches exact zero.
 *
 * But truncation has a DEADBAND, and a deadband has fixed points that are not
 * zero: with the increment to the lower integrator truncated as well, the
 * pair parks on a constant (measured s1 = -8, s2 = 16 at RES 0, where the
 * increment evaluates to -0.9955 and truncates away). That is a DC offset
 * that does not decay, which is the other half of the same mistake.
 *
 * So: v1 -- the bandpass state, where the whole resonant loop gain lives --
 * is TRUNCATED, which kills the oscillation. v2's increment is ROUNDED, which
 * has no deadband, so the lower integrator always walks back to zero instead
 * of parking. Measured over the whole knob, every slope: residual <= 1 LSB
 * everywhere and never oscillating, against 5 and 10 LSB before.
 *
 * Neither of these is the arithmetic shift FILTER.md 1.7 bans. A floor biases
 * every sample by half an LSB in ONE direction and an integrator accumulates
 * it into audible DC; truncation toward zero is odd-symmetric, so its bias is
 * exactly zero. The outputs are all rounded to nearest. */
static inline int32_t fm1_tpt_trunc24(int64_t p)
{
    /* Branchless, and it has to be: this is in the sample loop. A negative
     * value is nudged up by (1 << 24) - 1 before the shift, which turns the
     * shift's floor into a ceiling -- floor for positives and ceiling for
     * negatives IS truncation toward zero. Four integer ops, no compare, no
     * 64-bit negate. (The project already relies on >> of a negative being
     * arithmetic, here and in every output round below.) */
    return (int32_t)((p + ((p >> 63) & ((1 << 24) - 1))) >> 24);
}

static inline int32_t fm1_tpt_near24(int64_t p)
{
    return (int32_t)((p + (1 << 23)) >> 24);
}

/* The core, in the HOT domain: input and all three outputs are Q15 scaled up
 * by FM1_TPT_IN bits. A 24 dB cascade runs stage two straight off this, so
 * the signal between the stages keeps all 28 bits the state clamp allows
 * instead of being squeezed back through Q15 -- see fm1_filter_tick. */
static inline fm1_tpt_out_t fm1_tpt_tick_hot(fm1_tpt_t *t, int32_t x)
{
    fm1_tpt_out_t o;
    int32_t v3 = x - t->s2;
    int32_t v1 = fm1_tpt_trunc24((int64_t)t->a1 * t->s1 + (int64_t)t->a2 * v3);
    int32_t v2 = t->s2 +
                 fm1_tpt_near24((int64_t)t->a2 * t->s1 + (int64_t)t->a3 * v3);
    int32_t s1 = 2 * v1 - t->s1;
    int32_t s2 = 2 * v2 - t->s2;
    int32_t kv1 = (int32_t)(((int64_t)t->k * v1) >> 12);

    /* THE CLAMP, OR THE CURVE IN ITS PLACE. `dirt` is 0 for every filter
     * nobody has turned it up on, and then this is the line that shipped,
     * bit for bit. s2 keeps the hard clamp either way: s1 carries the
     * ringing (it is the bandpass tap) and is where the resonance lives, so
     * bending s1 is what squashes a peak as it grows. Bending s2 as well
     * would compress the lowpass OUTPUT, which is a different effect and one
     * the voice bus already has at the end of the chain. */
    if (t->dirt != 0)
        t->s1 = fm1_tpt_dirty(s1, t->dirt, t->dirt_r);
    else
        t->s1 = s1 > FM1_TPT_SMAX ? FM1_TPT_SMAX : (s1 < -FM1_TPT_SMAX ? -FM1_TPT_SMAX : s1);
    t->s2 = s2 > FM1_TPT_SMAX ? FM1_TPT_SMAX : (s2 < -FM1_TPT_SMAX ? -FM1_TPT_SMAX : s2);

    o.lp  = v2;
    o.bp  = v1;
    o.hp  = x - kv1 - v2;
    return o;
}

/* Hot -> Q15. Rounded on the way out, not floored: a floor holds a DC offset
 * of half a bit for ever, and this project has paid for that mistake five
 * times in other files. */
static inline int32_t fm1_tpt_cool(int32_t hot)
{
    return (hot + (1 << (FM1_TPT_IN - 1))) >> FM1_TPT_IN;
}

/* Clamp a hot sample to the same bound the integrator states use, so a value
 * handed from one stage to the next can never make a 64-bit product
 * inexact. 2^28 is 1024x full scale: sixty decibels of headroom where a Q15
 * hand-off had none. */
static inline int32_t fm1_tpt_hot_clamp(int32_t h)
{
    return h > FM1_TPT_SMAX ? FM1_TPT_SMAX : (h < -FM1_TPT_SMAX ? -FM1_TPT_SMAX : h);
}

static inline fm1_tpt_out_t fm1_tpt_tick(fm1_tpt_t *t, int32_t in)
{
    fm1_tpt_out_t o = fm1_tpt_tick_hot(t, in << FM1_TPT_IN);

    o.lp  = fm1_tpt_cool(o.lp);
    o.bp  = fm1_tpt_cool(o.bp);
    o.hp  = fm1_tpt_cool(o.hp);
    return o;
}

/* THE NORMALISED BANDPASS, k*v1, Q15 -- and its OWN entry point, because it
 * has exactly one caller and used to be a fourth member of the struct above.
 *
 * The raw v1 tap in `bp` has a peak magnitude of exactly Q, so taken straight
 * it reads -3.01 dB at RES 0 and +31.9 dB at RES 127 -- RESONANCE acting as a
 * 35 dB volume control on whatever takes it (FILTER.md B2). k*v1 peaks at
 * exactly 1.000 at every k, by construction, which is what F_BP wants. `bp`
 * stays raw because the notch (v0 - k*v1) and the EQ bells need it unscaled,
 * and because the slot resonator wants the gain.
 *
 * As a fourth struct member it LOOKED like every other caller -- the three EQ
 * bands, the slot resonator, both of the rack's filters -- was rounding and
 * returning a tap it never reads. MEASURED, it was not: these ticks are all
 * inlined, the dead member is scalarised away, and fm1_drone.cc compiles
 * byte-for-byte identically either way at -Os (and the three-voice drone probe
 * reports the same 564,889 cycles a block at 12 dB and 644,669 at 24 dB before
 * and after the split). So this is a contract, not a saving: the cost of an
 * output now sits with the one caller that asked for it, where no change of
 * inlining, optimisation level or struct shape can quietly hand it to the
 * other five. Do not expect a cycle count to move when something like this is
 * tidied -- measure it (scripts/measure-drone-cycles.sh, which takes -DSLOPE
 * now so the cascade can be priced too) before believing either direction.
 *
 * Here it costs two subtractions, and they are not a reconstruction trick:
 * lp + k*v1 + hp = x is the state-variable filter's defining identity, and
 * `hp` is literally formed as x - kv1 - v2 one function up. So x - hp - lp is
 * kv1 exactly -- same integer, every sample, no rounding anywhere near it --
 * and the cooling that follows is the same cooling the member used to get. */
static inline int32_t fm1_tpt_tick_bpn(fm1_tpt_t *t, int32_t in)
{
    int32_t x = in << FM1_TPT_IN;
    fm1_tpt_out_t o = fm1_tpt_tick_hot(t, x);

    return fm1_tpt_cool(x - o.hp - o.lp);
}

/* --- one pole, 6 dB per octave ------------------------------------------
 *
 * The same bilinear transform, one integrator instead of two. It is here
 * because the 6 dB slope was the last thing in the instrument still tuned
 * from the CHAMBERLIN table, and it did not agree with the other two: at
 * CUT 120 it measured a real 15116 Hz where 12 dB managed 2974 and 24 dB
 * 1909. Three slopes, three different filters. Changing SLOPE moved the
 * corner by an octave and a half as a side effect, which is not what that
 * knob is for.
 *
 * The coefficient is g / (1 + g), and it is derived from the reciprocal
 * already written rather than from a second divide: fm1_tpt_recip(den)
 * returns 2^48 / den, so with den = (1 + g) in Q24 that is Q24 of 1/(1 + g),
 * and g/(1+g) is one minus it.
 */
typedef struct {
    int32_t g1;             /* g / (1 + g), Q24 */
    int32_t s;              /* the integrator, 3 bits hot like the SVF */
} fm1_tpt1_t;

static inline void fm1_tpt1_set_pitch(fm1_tpt1_t *t, int32_t pitch)
{
    int32_t g = fm1_tpt_g(pitch);
    t->g1 = (1 << 24) - fm1_tpt_recip((uint32_t)((1 << 24) + g));
}

static inline void fm1_tpt1_clear(fm1_tpt1_t *t) { t->s = 0; }

static inline void fm1_tpt1_init(fm1_tpt1_t *t)
{
    t->s = 0;
    fm1_tpt1_set_pitch(t, 64 * 128);
}

/* Returns the LOW pass; the high pass is the input minus it, which is exact
 * here in a way it is not for a Chamberlin. */
static inline int32_t fm1_tpt1_lp(fm1_tpt1_t *t, int32_t in)
{
    int32_t x = in << FM1_TPT_IN;
    int32_t v = (int32_t)(((int64_t)(x - t->s) * t->g1 + (1 << 23)) >> 24);
    int32_t y = v + t->s;
    int32_t s = y + v;

    t->s = s > FM1_TPT_SMAX ? FM1_TPT_SMAX : (s < -FM1_TPT_SMAX ? -FM1_TPT_SMAX : s);
    return (y + (1 << (FM1_TPT_IN - 1))) >> FM1_TPT_IN;
}

#endif /* FM1_TPT_H */
