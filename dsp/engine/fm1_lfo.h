/* SPDX-License-Identifier: MIT
 *
 * The LFOs: four shaped, rate-controlled modulators, shared by every voice.
 *
 * Shared rather than per-voice, and that is the whole point of them. Per-voice
 * independence already exists -- fm1_drift.h wanders freely inside each voice,
 * at its own rate, from its own seed. Four global LFOs give the opposite and
 * more useful thing: COHERENT movement, all four voices breathing together,
 * which is a sound the drift cannot make however it is set.
 *
 * They run at BLOCK rate, 172.27 Hz. Everything they modulate is decided once
 * a block anyway (docs/SIGNAL_PATH.md section 8), so a per-sample LFO would
 * cost 256 times as much to produce a value nothing reads. That caps them
 * around 86 Hz, and the table stops well below it at 20 Hz -- audio-rate
 * modulation is what the FM operators are for.
 */
#ifndef FM1_LFO_H
#define FM1_LFO_H

#include "../shared/fm1_fixed.h"
#include "../shared/fm1_lfo_table.h"
#include "fm1_params.h"   /* LFP_* */
/* The oscillator's table, read at a 64th of its resolution -- an LFO
 * moves a parameter, not a speaker, and 1024 points across a cycle is
 * already finer than anything downstream can use. Exact beats a
 * parabola here for the cost of a table we already generate. */
#include "../shared/fm1_sine_table.h"

/* Order is the order the knob steps through: the four periodic shapes first,
 * then the two random ones. S&H is a MODE rather than a separate module --
 * same cost, one less concept, and it means you can have four of them. */
enum {
    /* SINE first, and the default. It is the shape an LFO is assumed to be
     * until told otherwise, and it was missing entirely -- the list went
     * straight to the triangle, which is the cheap approximation of it. */
    LFO_SINE = 0,
    LFO_TRI,
    LFO_SAW,            /* falling */
    LFO_RAMP,           /* rising */
    LFO_SQR,
    LFO_SH,             /* sample and hold: a new level each cycle */
    LFO_SMOOTH,         /* the same levels, SLEWed: random but gradual */
    LFO_NMODES
};

/* --- SLEW -----------------------------------------------------------------
 *
 * How much of the cycle LFO_SMOOTH spends ramping from this cycle's level to
 * the next. The rest of the cycle it HOLDS, exactly as S&H does.
 *
 * MEASURED AS A FRACTION OF THE CYCLE, NOT IN MILLISECONDS, and that is the
 * whole design. A slew expressed as a time changes character with the rate:
 * 50 ms of glide is a total smear on a 20 Hz LFO whose whole cycle is 50 ms,
 * and an inaudible blip on a hundred-second one. Set as a fraction, the SHAPE
 * of the wave is invariant under RATE -- turn the rate knob and you get the
 * same gesture faster or slower, which is what makes this a musical control
 * rather than a time constant you have to re-dial every time you change
 * speed. (It is also why JITTER composes with it for free: a cycle running
 * 30% long ramps for 30% longer and looks identical.)
 *
 * THE KNOB IS A SQUARE TAPER:
 *
 *     span = (v / 127)^2  of the cycle,  v = 0..127
 *
 * because the interesting range is all at the bottom -- 2% and 8% are
 * different instruments, 70% and 80% are the same gesture -- and a linear
 * 0..127 would put thirteen of its hundred and twenty-eight positions below
 * 10%. The square puts FORTY-ONE there (v = 0..40, the last being 9.92%) and
 * EIGHTEEN between 2% and 8% (v = 18..35) against a linear eight. The top
 * half of the knob, 64..127, spans 25.4% to 100%: coarse, and nothing is
 * lost, because that is the region where one position sounds like the next.
 *
 * THE BOTTOM STEP IS NOT WASTED, which is what rules out a cube law. The
 * LFOs run at BLOCK rate, so the finest slew that is anything other than a
 * step is ONE BLOCK: at the table's slowest rate, 0.01 Hz, a cycle is
 * 17227 blocks and one block is 0.0058% of it. The square's first position,
 * v = 1, is 1/16129 = 0.0062% -- one block and a sixteenth. The taper
 * bottoms out exactly where the engine does. A cube would have spent its
 * first twenty-five positions below one block of anything.
 *
 * AND THE TWO ENDS ARE THE TWO EXISTING BEHAVIOURS, exactly:
 *
 *     SLEW 0    -> span 0, the ramp never starts: the level is held for the
 *                  whole cycle. Bit-identical to LFO_SH.
 *     SLEW 127  -> span 1.0, the ramp fills the cycle: bit-identical to what
 *                  LFO_SMOOTH did before this control existed.
 *
 * so the knob SPANS the two modes rather than sitting beside them. Both are
 * asserted in dsp/tests/test_mix.cc rather than described.
 *
 * SLEW DOES NOT TOUCH LFO_SH. They stay two stored enum values and LFO_SH
 * stays a hard step at every slew setting, for three reasons: a patch saved
 * with S&H must not change character because a control it never knew about
 * defaults to full; "S&H" is the name of a hard step and a slewed one is not
 * one; and the knob reaching the same sound from the other end means nobody
 * is denied anything -- LFO_SMOOTH at slew 0 IS S&H, proved below. What the
 * separation buys is that S&H costs one load and no arithmetic, which is the
 * right thing for the mode whose whole character is that it does not move.
 *
 * THE RAMP IS AT THE END OF THE CYCLE, not the start. Hold, then glide into
 * the next value -- which is what a slew limiter does to a stepped signal,
 * and what makes both identities above EXACT rather than merely similar: a
 * front-loaded ramp would arrive at the next level a cycle early and leave
 * slew 0 playing S&H's sequence one step out of phase.
 */
/* The span in Q16, from the knob. 65536 * v^2 / 127^2, rounded.
 *
 * 65536 * 16129 = 1,057,030,144, which fits a uint32 with room to spare --
 * no 64-bit arithmetic and certainly no pow(). The two divides are by a
 * CONSTANT and live here rather than in fm1_lfo_block: this runs when the
 * knob moves or when a matrix row pushes SLEW, not once per block per LFO.
 * (fm1_lfo_block's own `nx * energy / 127` is a divide in a hotter place
 * than this one.) */
#define FM1_LFO_SLEW_SPAN(v) \
    ((((uint32_t)(v) * (uint32_t)(v) * 65536u) + 8064u) / 16129u)

/* The SAME fraction in THOUSANDTHS OF A PERCENT, for the screen.
 *
 * Not `span * 100000 / 65536` from the macro above, which would be the
 * honest spelling and overflows: 65536 * 100000 is 6.55e9. Scaling the
 * square directly keeps the worst case at 127^2 * 100000 = 1.613e9, inside
 * a uint32 -- and it is the same v^2/127^2, so the screen and the ramp
 * cannot round apart. */
#define FM1_LFO_SLEW_MPCT(v) \
    ((((uint32_t)(v) * (uint32_t)(v) * 100000u) + 8064u) / 16129u)

/* Six characters at most, to match the knob column (fm1_pages.h). */
static const char *const FM1_LFO_MODE_NAME[LFO_NMODES] = {
    "SINE", "TRI", "SAW", "RAMP", "SQR", "S&H", "SMOOTH"
};

/* FM1_LFOS lives in fm1_params.h, included above. It sizes the modulation
 * target map's LFO category, which is declared there, so a copy here would
 * be a second truth about the same number. */

typedef struct {
    uint32_t phase;         /* full 32 bits span one cycle; wraps for free */
    uint32_t inc;           /* added per BLOCK, from fm1_lfo_inc[] */
    uint32_t offset;        /* PHASE knob, as a fraction of a cycle */
    uint32_t rng;           /* per-LFO, or four S&H modes would agree */
    int16_t  cur, nxt;      /* the random modes' endpoints */
    uint8_t  mode;          /* the WAVE */
    uint8_t  amount;        /* 0..127 */
    uint32_t base_inc;      /* the rate asked for, before JITTER bends it */
    /* This cycle's JITTER bend, as a Q15 multiplier on base_inc: 32768 is
     * the nominal period, 16384 half, 49152 one and a half. Keeping the
     * DEVIATION rather than the bent increment is what lets RATE and JITTER
     * be set independently -- inc is always base_inc * jit_q15, so whichever
     * of the two moves, the other survives. */
    uint16_t jit_q15;
    uint8_t  jitter;        /* how far the period wanders, cycle to cycle */
    uint8_t  energy;        /* how far the random modes jump */
    uint8_t  pol;           /* LFP_* */
    /* SYNC: 0 = free, RATE decides. Non-zero is an FM1_SY_* subdivision and
     * RATE is then dead -- the transport decides. Kept HERE rather than
     * derived and forgotten, because a tempo change has to re-derive the
     * increment and needs to know which LFOs asked for one. */
    uint8_t  sync;
    /* SLEW, pre-chewed into the two numbers the block needs. The knob byte
     * itself is not kept -- the engine's gacc_ already holds it, and a
     * second copy is a second truth.
     *
     * slew_at   where in the cycle the ramp begins: 65536 - span. The hold
     *           runs from 0 to here and the ramp from here to the wrap.
     * slew_g    the ramp's gain, ceil(65536 / span), so that
     *           (frac - slew_at) * slew_g reaches full scale by the end of
     *           the cycle. CEILING rather than nearest, so the ramp always
     *           ARRIVES: rounding down would leave the LFO a few parts in a
     *           thousand short of the level it is supposed to be holding
     *           when the next one is drawn.
     *
     * Zero in slew_g is the sentinel for a HARD STEP, which is why the
     * smallest real span is 4 (v = 1) and g therefore never exceeds 16384 --
     * both numbers fit a uint16 with the top bit spare. */
    uint16_t slew_at;
    uint16_t slew_g;
} fm1_lfo_t;

/* xorshift32. Cheap, and its only job is to sound unrelated to itself. */
static inline uint32_t fm1_lfo_rand(fm1_lfo_t *l)
{
    uint32_t x = l->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    l->rng = x ? x : 0x1234567u;    /* zero is a fixed point: never let it in */
    return l->rng;
}

static inline void fm1_lfo_init(fm1_lfo_t *l, uint32_t seed)
{
    l->phase = 0;
    l->inc = fm1_lfo_inc[0];
    l->offset = 0;
    l->rng = seed ? seed : 0x9E3779B9u;
    l->mode = LFO_SINE;
    l->base_inc = l->inc;
    l->jit_q15 = 32768u;        /* no bend yet: inc == base_inc */
    l->jitter = 0;
    l->energy = 127;
    l->pol = LFP_BI;
    l->amount = 0;
    /* FULL SLEW, so an untouched LFO_SMOOTH is what LFO_SMOOTH always was. */
    l->slew_at = 0u;
    l->slew_g  = 1u;
    l->cur = 0;
    l->sync = 0u;
    l->nxt = (int16_t)((int32_t)(fm1_lfo_rand(l) >> 16) - 32768);
}

/* The phase increment for a Q8 knob position -- the byte plus its fraction.
 *
 * Shared with the drift, which runs on the same table so the two speak the
 * same hertz. Linear between adjacent entries: the table is exponential, but
 * one step is a ratio of 1.062, and interpolating a 6% span linearly is
 * within 0.1% of the geometric answer. Nobody hears 0.1% of an LFO rate. */
static inline uint32_t fm1_lfo_inc_q8(int32_t q8)
{
    int32_t i, f;
    uint32_t a, b;

    if (q8 < 0) q8 = 0;
    if (q8 > (FM1_LFO_RATES - 1) << 8) q8 = (FM1_LFO_RATES - 1) << 8;
    i = q8 >> 8;
    f = q8 & 255;
    if (i >= FM1_LFO_RATES - 1 || !f) return fm1_lfo_inc[i];
    a = fm1_lfo_inc[i];
    b = fm1_lfo_inc[i + 1];
    return a + (uint32_t)(((uint64_t)(b - a) * (uint32_t)f) >> 8);
}

/* The increment actually in force: the rate asked for, bent by whatever
 * JITTER rolled for this cycle.
 *
 * ONE expression, called from both the rate knob and the cycle boundary, so
 * the two cannot drift apart. The multiply widens to 64 bits because
 * base_inc reaches 4.99e8 at 20 Hz and jit_q15 reaches 49151, which is 2.4e13
 * -- a 32-bit product would wrap and the LFO would jump to a random speed.
 * It is a multiply and a shift, no divide: a 64/32 divide would not link
 * (dsp/target/check.sh bans __udivdi3) and is not needed.
 *
 * Clamped above zero, because an increment of 0 is an LFO that stops. */
static inline uint32_t fm1_lfo_cur_inc(const fm1_lfo_t *l)
{
    uint32_t i = (uint32_t)(((uint64_t)l->base_inc * l->jit_q15) >> 15);
    return i ? i : 1u;
}

/* RATE takes effect NOW, mid-cycle, at any JITTER setting.
 *
 * It used to write base_inc and stop there whenever JITTER was on, leaving
 * inc to pick the new rate up at the next cycle wrap -- which at 0.01 Hz is
 * a hundred seconds away. Since phase advances by inc and nothing else, a
 * change to inc changes the FREQUENCY and leaves the phase exactly where it
 * was: no step, no click, no reason to defer it.
 *
 * The deferral was JITTER's rule ("bends the NEXT period, not this one")
 * applied to the knob as well, and the two are not the same thing: the knob
 * is someone asking for a different speed. Multiplying through jit_q15 keeps
 * jitter's rule intact anyway -- a cycle running 30% slow goes on running
 * 30% slow at the new rate rather than snapping back to nominal, so the
 * wander survives the rate change instead of being flattened by it. */
static inline void fm1_lfo_set_rate_q8(fm1_lfo_t *l, int32_t q8)
{
    l->base_inc = fm1_lfo_inc_q8(q8);
    l->inc = fm1_lfo_cur_inc(l);
}
/* THE INCREMENT DIRECTLY, for a synced LFO whose rate came from the clock
 * rather than from the table.
 *
 * Goes through base_inc and fm1_lfo_cur_inc for the same reason
 * fm1_lfo_set_rate_q8 does: JITTER is a multiplier on the asked-for rate,
 * and writing `inc` straight would flatten whatever wander was in flight.
 * A synced LFO with JITTER on is a strange thing to ask for, but it is
 * askable, and this is the one line that decides whether it behaves. */
static inline void fm1_lfo_set_inc(fm1_lfo_t *l, uint32_t inc)
{
    l->base_inc = inc ? inc : 1u;
    l->inc = fm1_lfo_cur_inc(l);
}

static inline void fm1_lfo_set_jitter(fm1_lfo_t *l, uint8_t v)
{
    l->jitter = v;
    if (!v) {                           /* straight back to the asked rate */
        l->jit_q15 = 32768u;
        l->inc = l->base_inc;
    }
}
static inline void fm1_lfo_set_energy(fm1_lfo_t *l, uint8_t v) { l->energy = v; }

/* SLEW, 0..127. See the block comment above the enum for the taper and why
 * it is a fraction of the cycle rather than a time. */
static inline void fm1_lfo_set_slew(fm1_lfo_t *l, uint8_t v)
{
    uint32_t span;

    if (v > 127u) v = 127u;
    if (!v) {                           /* a hard step, exactly LFO_SH */
        l->slew_at = 0u;
        l->slew_g  = 0u;
        return;
    }
    span = FM1_LFO_SLEW_SPAN(v);        /* 4 .. 65536 */
    l->slew_at = (uint16_t)(65536u - span);
    l->slew_g  = (uint16_t)((65536u + span - 1u) / span);
}
static inline void fm1_lfo_set_pol(fm1_lfo_t *l, uint8_t v)
{ l->pol = v < LFP_NPOL ? v : LFP_BI; }

/* Restart the cycle. TRIG bound to a voice calls this when that voice
 * opens, which is the difference between an LFO that happens to be
 * somewhere and one that starts WITH the note. */
static inline void fm1_lfo_retrig(fm1_lfo_t *l)
{
    l->phase = 0;
    l->cur = l->nxt;
}
static inline void fm1_lfo_set_rate(fm1_lfo_t *l, uint8_t rate)
{
    fm1_lfo_set_rate_q8(l, (int32_t)rate << 8);
}

static inline void fm1_lfo_set_mode(fm1_lfo_t *l, uint8_t mode)
{
    if (mode < LFO_NMODES) l->mode = mode;
}

static inline void fm1_lfo_set_amount(fm1_lfo_t *l, uint8_t amount)
{
    l->amount = amount;
}

/* PHASE shifts where in the cycle the output is read from rather than
 * restarting the LFO. Turning it on a running modulator should slide the
 * waveform under you, not retrigger it: two LFOs set a quarter apart is a
 * thing people want, and it must not depend on when each was last touched. */
static inline void fm1_lfo_set_phase(fm1_lfo_t *l, uint8_t phase)
{
    l->offset = (uint32_t)phase << 25;      /* 128 steps spans a full cycle */
}

/* One block. Returns the modulation, Q15 bipolar, already scaled by AMOUNT.
 *
 * AMOUNT scales by >> 7 rather than / 127, so full scale is 127/128 of the
 * range -- 0.07 dB short, and worth it to keep a divide out of something that
 * runs four times a block forever.
 */
static inline q15_t fm1_lfo_block(fm1_lfo_t *l)
{
    uint32_t before = l->phase;
    uint32_t p;
    int32_t v;

    l->phase += l->inc;
    /* Unsigned wrap IS the cycle boundary: no counter, no compare against a
     * period, and it stays exact however long the LFO runs. */
    if (l->phase < before) {
        int32_t nx;
        l->cur = l->nxt;
        nx = (int32_t)(fm1_lfo_rand(l) >> 16) - 32768;
        /* ENERGY scales how far a random mode is willing to jump. At zero
         * the levels collapse toward the middle and S&H becomes a slow
         * shimmer rather than a staircase; at full it uses the whole
         * range, which is what it always did. */
        if (l->energy < 127) nx = (nx * (int32_t)l->energy) / 127;
        l->nxt = (int16_t)nx;

        /* JITTER bends the NEXT period, not this one -- a jitter value that
         * changed mid-cycle would be a glitch rather than a wander. Chosen
         * once per cycle, so a jittered LFO is still periodic, just not
         * regular. (The RATE knob is a different matter and is not deferred:
         * see fm1_lfo_set_rate_q8.)
         *
         * Stored as the DEVIATION, +-50% of the period at full jitter, and
         * applied through the same expression the rate knob uses. */
        if (l->jitter) {
            uint32_t r = fm1_lfo_rand(l) >> 17;         /* 0..32767 */
            int32_t  d = ((int32_t)r - 16384) * (int32_t)l->jitter / 127;
            l->jit_q15 = (uint16_t)(32768 + d);
            l->inc = fm1_lfo_cur_inc(l);
        }
    }

    p = (l->phase + l->offset) >> 16;       /* 0..65535 within the cycle */

    switch (l->mode) {
    case LFO_SINE: {
        /* p is 0..65535 across the cycle and the table is 1024 points with
         * a guard entry, so this is an index and a sixth of interpolation.
         * The guard is what lets the last step reach for t[1024] without a
         * wrap test. */
        uint32_t ti = p >> 6, tf = p & 63u;
        int32_t a = fm1_sine_table[ti], b = fm1_sine_table[ti + 1];
        v = a + (((b - a) * (int32_t)tf) >> 6);
        break;
    }
    case LFO_TRI:
        v = (p < 32768u) ? (int32_t)p * 2 - 32768
                         : 98304 - (int32_t)p * 2;
        break;
    case LFO_SAW:
        v = 32767 - (int32_t)p;
        break;
    case LFO_RAMP:
        v = (int32_t)p - 32768;
        break;
    case LFO_SQR:
        v = (p < 32768u) ? 32767 : -32768;
        break;
    case LFO_SH:
        v = l->cur;
        break;
    case LFO_SMOOTH:
    default: {
        /* Linear from this cycle's level to the next, over the last SLEW of
         * the cycle. Not a curve: the
         * corner at each endpoint is inaudible on something whose whole job
         * is to move slowly, and a cubic here would cost more than the rest
         * of the LFO put together.
         *
         * Both halves are shifted down one bit BEFORE the multiply, and that
         * is not fussiness. The endpoints each span the full signed range, so
         * their difference reaches +-65535, and frac reaches 65535:
         *
         *     65535 * 65535 = 4,294,836,225   > INT32_MAX
         *
         * which wraps negative and snaps the output to the opposite rail. It
         * only fires when two consecutive random endpoints land far apart, so
         * it shows up as an occasional click in whatever the LFO reaches --
         * roughly one cycle in two, found by a test rather than by ear.
         *
         * (delta/2) * (ramp/2) >> 14 is the same value with two bits of
         * precision traded for a factor of four of headroom.
         *
         * `l->phase`, NOT `p`. The PHASE knob shifts where the periodic
         * shapes are READ from; the random endpoints change at the real
         * wrap, so offsetting the ramp against them would tear it. */
        uint32_t frac = l->phase >> 16;                     /* 0..65535 */
        int32_t  delta, ramp;

        /* SLEW 0: the ramp never starts, so the level stands for the whole
         * cycle. The same `v = l->cur` LFO_SH runs, reached by a compare --
         * which is also the proof that the two ends of the knob are the two
         * existing modes rather than approximations of them. */
        if (!l->slew_g) { v = l->cur; break; }

        /* HOLD, then RAMP. Below slew_at nothing has moved yet; above it the
         * gain carries the remaining fraction up to full scale. The product
         * cannot overflow: (frac - slew_at) < span and slew_g is 65536/span
         * rounded up, so it stays within a few counts of 65536 whatever the
         * span -- the clamp is there for the rounding, not for the range. */
        if (frac <= l->slew_at) {
            ramp = 0;
        } else {
            uint32_t r = (frac - l->slew_at) * (uint32_t)l->slew_g;
            ramp = (int32_t)(r > 65535u ? 65535u : r);
        }
        delta = (int32_t)l->nxt - (int32_t)l->cur;
        v = (int32_t)l->cur + (((delta >> 1) * (ramp >> 1)) >> 14);
        break;
    }
    }

    if (v > Q15_ONE) v = Q15_ONE;
    if (v < Q15_MIN) v = Q15_MIN;

    /* POLARITY: which half of the swing comes out.
     *
     * Folded rather than clipped -- POS maps the whole cycle into 0..+1
     * instead of flattening its lower half, so the SHAPE survives and only
     * the range changes. A clipped triangle would be a triangle for half a
     * cycle and a flat line for the other, which is a different wave, not a
     * different polarity. */
    if (l->pol == LFP_POS)      v = (v + 32768) >> 1;
    else if (l->pol == LFP_NEG) v = (v - 32768) >> 1;

    return (q15_t)((v * (int32_t)l->amount) >> 7);
}

#endif /* FM1_LFO_H */
