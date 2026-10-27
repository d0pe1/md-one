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
} fm1_tpt_t;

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
