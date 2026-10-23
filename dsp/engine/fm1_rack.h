/* SPDX-License-Identifier: MIT
 *
 * The FX patchbay: four effect channels, each with one effect and one cable.
 *
 * This is a PATCHBAY, not an insert rack. The question a patch answers is not
 * "what order are the blocks in" but "where does this output go" -- the
 * modular question. Every node, voice or effect, owns exactly one destination,
 * like a cable leaving a jack:
 *
 *     VOICE 1 --> FX1        FX1 [COMB]   --> FX2
 *     VOICE 2 --> FX1        FX2 [CHORUS] --> OUT
 *     VOICE 3 --> OUT        FX3 [OFF]    --> ---
 *     VOICE 4 --> ---        FX4 [OFF]    --> ---
 *
 * A channel has no input control. Whatever is routed TO it sums at its input;
 * routing is what fills it. Set a channel's destination to OFF and everything
 * feeding it goes silent, because the cable is unplugged -- no mute logic and
 * no special case.
 *
 * An earlier version of this file was a reorderable chain of slots with a
 * "PAR" flag to fake branching. That was the wrong model: a chain is a mixing
 * desk's insert rack, and branching is not a special case in a patchbay, it is
 * just two cables pointing at the same place.
 *
 * --- FEEDBACK ---------------------------------------------------------------
 *
 * Any cable is legal, including FX2 -> FX1 and FX1 -> FX1.
 *
 * Nodes are visited in index order within each sample. A cable pointing
 * FORWARD lands in its target's accumulator before that target runs, so it
 * arrives the same sample with no delay at all. A cable pointing BACKWARD
 * lands after the target has already run, so it is picked up on the next
 * sample -- one sample, 22 microseconds.
 *
 * That falls out of the evaluation order; there is no cycle detection and no
 * graph sort. It is also why this is evaluated per SAMPLE and not per block:
 * at block granularity the same cable would cost 256 samples, and a 5.8 ms
 * loop is not feedback, it is a slapback echo welded into the signal path at
 * 172 Hz. VCV Rack behaves the same way and for the same reason.
 *
 * What feedback does still need is a LEVEL guard. A loop with gain >= 1 grows
 * without bound, and int32 wraps long before anything musical happens --
 * wrapping turns a scream into white noise, which is the one failure mode
 * that is not fun. Accumulators are clamped, so a runaway saturates into the
 * soft clip and screams instead.
 *
 * C++ only: this header lives inside namespace fm1.
 */
#ifndef FM1_RACK_H
#define FM1_RACK_H

#include "../shared/fm1_fixed.h"
#include "../shared/fm1_crush_table.h"
#include "fm1_tpt.h"

/* The effect types and the routing targets, with their names. They live in
 * their own header because this one embeds braids::Svf and is therefore C++
 * only, while the firmware's UI is C and has to put an effect name and a
 * destination on the screen.
 *
 * There IS a reverb and a delay now. The old argument against them -- the
 * output goes to a DAW where both are free -- was an argument about mixing,
 * and this is an instrument you play: a drone being shaped through its own
 * tail is a different act from one printed dry and treated afterwards. */
#include "fm1_route.h"

/* The sample line's geometry is in fm1_route.h, with the arithmetic that
 * chose its size: FM1_FX_LINE, FM1_FX_CWIN, FM1_FX_DMIN/DMAX. It lives
 * there because the UI turns the TIME knob into milliseconds and this
 * header is C++ only. */

/* Accumulator clamp. The bus legitimately reaches about 4.0 with four voices
 * at full level; 8.0 is double that, so normal playing never touches this and
 * only a feedback loop can. */
#define FM1_FX_CEIL  (8 * 32768)

namespace fm1 {

/* A one-pole low pass with a 32-BIT multiply, specified by its COEFFICIENT
 * rather than by a corner frequency.
 *
 * fm1_tpt1_t is the house one-pole and the delay uses it, correctly: one
 * per channel, a 64-bit multiply, an exact corner. This is not that, twice
 * over, and both departures were forced by measurement.
 *
 * The 32-bit multiply, because the reverb needs four of these per sample
 * and a 64-bit multiply is the most expensive thing on this ISA -- a
 * damping control alone would have cost about 1.5% of the audio budget.
 *
 * The coefficient, because a reverb's damper is not a tone control. It runs
 * INSIDE the loop, so the player hears its per-pass attenuation, not its
 * corner: at a = 0.554 -- which is a corner of 12.5 kHz, as high as the
 * instrument's tuning table goes, and sounds like no filtering at all --
 * broadband energy drops 4.2 dB on every pass, and the network passes
 * twenty-four times a second. The twenty-second setting measured four.
 * So a == 1.0 has to be reachable and has to mean a plain wire.
 *
 * Q12, not Q15: the signal here reaches 4.0, so a Q15 coefficient would
 * put the product at 2^33 and wrap. Q12 peaks at 2^30. And it ROUNDS,
 * because this sits inside the feedback loop -- a floored one-pole settles
 * half a step below its input for ever, and the loop multiplies that bias
 * by 1/(1-g).
 */
typedef struct { int32_t a; int32_t s; } fx_lp1_t;

/* --- the reverb's memory map ---------------------------------------------
 *
 * Carved out of the same per-channel line the delay uses, because only one
 * effect is ever loaded at a time. Four diffusion allpasses in series feed
 * a four-line feedback delay network:
 *
 *     in -> AP0 -> AP1 -> AP2 -> AP3 -+-> [line 0..3] -> damp -> Hadamard -+
 *                                     ^                                    |
 *                                     +------------------------------------+
 *
 * Chosen over the Schroeder/Freeverb bank of eight parallel combs plus four
 * allpasses, which is the shape most small reverbs take. An FDN gets a
 * denser tail from half the lines, because every line feeds every other one
 * rather than running beside it -- and its mixing matrix costs NO
 * MULTIPLIES. A 4x4 Hadamard is two butterfly stages, eight adds, and it is
 * orthonormal: the network neither gains nor loses energy on its own, so
 * the decay is whatever the feedback gain says it is and nothing else.
 *
 * Every length is prime, so the modes of one line never line up with
 * another's and the tail does not ring at a pitch. The longest is 2411
 * samples, 55 ms.
 *
 * These lengths are in INT32 WORDS, not int16 samples: the reverb reads the
 * channel's 32 KiB as 8192 words rather than 16384 half-words, for the
 * reason set out above fx_line_pack. So it has half the slots the delay
 * does -- 8094 of 8192 -- and twice the resolution in each.
 */
#define FM1_RV_LINES 4
static const uint16_t FX_RV_APB[FM1_RV_LINES] = {    0,  113,  280,  521 };
static const uint16_t FX_RV_APL[FM1_RV_LINES] = {  113,  167,  241,  347 };
static const uint16_t FX_RV_B[FM1_RV_LINES]   = {  868, 2127, 3710, 5683 };
static const uint16_t FX_RV_L[FM1_RV_LINES]   = { 1259, 1583, 1973, 2411 };

static inline void fx_lp1_set(fx_lp1_t *f, int32_t a_q12)
{
    if (a_q12 < 1) a_q12 = 1;           /* zero would freeze the line */
    if (a_q12 > 4096) a_q12 = 4096;     /* 1.0: a wire */
    f->a = a_q12;
}

static inline int32_t fx_lp1_tick(fx_lp1_t *f, int32_t x)
{
    int32_t d = (x - f->s) * f->a;
    f->s += d >= 0 ? (d + 2048) >> 12 : -((-d + 2048) >> 12);
    return f->s;
}

struct fx_chan_t {
    uint8_t  type;
    uint8_t  p1, p2;        /* meaning is per type; see fx_chan_tick */
    uint8_t  mix;           /* dry/wet for this channel, 0..127 */
    /* FOUR cables out, each a destination and a gain -- the same fan-out a
     * voice has. An effect with one cable could only ever be in series;
     * with four it can feed the mix and another effect at once, which is
     * what "patchbay" was supposed to mean. `---` unplugs a cable. */
    uint8_t  dest[FM1_NODE_OUTS];
    uint8_t  gain[FM1_NODE_OUTS];

    uint32_t phase;         /* chorus LFO */

    /* Does this effect READ the delay line? Only the chorus does.
     *
     * The line was written on every sample by every active channel
     * regardless of type, so a LOWPASS channel spent two stores a sample --
     * 2 KiB a block -- filling an 8 KiB buffer it never looked at. That is
     * pure plumbing, and plumbing is most of what an FX channel costs:
     * measured, FX_LP came to 3.07% of the audio budget where two
     * Svf.Process calls account for about 1.6% of it.
     *
     * Decided when the type changes, not tested per sample. */
    uint8_t  taps;
    /* P1 again, Q8 -- the chorus reads the byte, the filters read this. */
    int32_t  p1_q8;
    /* TRAPEZOIDAL, like the voice filter. These were braids::Svf, which is a
     * Chamberlin and is only well behaved below about fs/6 -- the same
     * ceiling that made the voice's 24 dB lowpass stop opening at a real
     * 1909 Hz while its panel read 12.5 kHz. The rack had it too, silently.
     *
     * Two of them, one per channel side, because the rack is stereo. */
    fm1_tpt_t   tpt[2];

    /* CRUSH. The downsampler is a phase accumulator exactly like an
     * oscillator -- add cr_inc every sample, latch whenever it crosses 1.0
     * -- which is what lets the rate be FRACTIONAL. A "hold for N samples"
     * counter would have given eight usable settings across the knob and
     * then eight more that all read 1, which is the collapse DRIFT and
     * GLIDE were both caught doing (docs/HANDOFF.md, bug family 3).
     *
     * cr_inc and cr_step are derived when a knob moves, not per sample:
     * cr_step needs a divide to get from the knob to a bit count. */
    uint32_t cr_acc;        /* Q16, wraps at 1.0 */
    uint32_t cr_inc;        /* Q16, from fm1_crush_inc[] */
    int32_t  cr_step;       /* quantiser step in bus units; 1 is transparent */
    int32_t  cr_hold[2];    /* the held sample, already quantised */

    /* DELAY. d_q8 CHASES d_tgt rather than jumping to it, which is what
     * makes turning TIME a tape glide instead of a click: a delay line read
     * at a suddenly different point is a discontinuity, and there is no
     * crossfade cheap enough to hide one at this sample rate. The slew rate
     * is a pitch bend of about two semitones while the knob moves. */
    int32_t  d_q8;          /* current read offset, Q8 samples */
    int32_t  d_tgt;         /* where TIME says it should be */
    int32_t  fb;            /* feedback, Q7, 0 .. 122 (0.95) */
    fm1_tpt1_t damp;        /* one pole in the feedback path: repeats darken */

    /* REVERB. Cursors rather than one shared write pointer, because the
     * four lines are different prime lengths and that is the whole point
     * of them -- a shared pointer would need a modulo per line per sample. */
    uint16_t rv_api[FM1_RV_LINES];      /* diffusion allpass cursors */
    uint16_t rv_i[FM1_RV_LINES];        /* delay network cursors */
    fx_lp1_t rv_damp[FM1_RV_LINES];     /* one pole in each line */
    int32_t  rv_g;                      /* decay, Q12, with the matrix's
                                         * 1/2 already folded in */

    /* Input accumulator. Persists ACROSS samples, which is what gives a
     * backward cable its one-sample delay for free. */
    int32_t  acc[2];

    /* int32, not int16.
     *
     * The comb taught this one: its delay line stored Q15 and saturated
     * INSIDE the loop, before any output gain, so it never showed as clipping
     * in a rendered file -- it just sounded harsh, and cost a day to find.
     * This sits on a bus carrying up to 4.0, so an int16 line would clip on
     * every loud patch for exactly the same invisible reason.
     *
     * -- and that is still true, which is why fx_line_pack scales the bus by
     * four on the way in and soft-clips rather than saturating. The line
     * reaches 4.0; it costs two bits of resolution, and it bought 16 times
     * as many samples, which is the difference between a chorus and a
     * delay. See the size arithmetic in fm1_route.h.
     *
     * A UNION, because that trade is not the right one for every effect.
     * The chorus and the delay want samples and can afford the two bits;
     * the reverb cannot, and reads the same 32 KiB as 8192 int32 words at
     * full bus resolution. One effect is loaded at a time and the buffer is
     * cleared on every type change, so the two views never meet. */
    union {
        int16_t s16[FM1_FX_LINE];
        int32_t s32[FM1_FX_LINE / 2];
    } line;
};

struct fx_rack_t {
    fx_chan_t ch[FM1_FX_CHANS];
    uint32_t  cursor;       /* delay write position, continuous across blocks */

    /* What this sample's channels sent to a MIX BUS. The rack cannot write
     * the bus buffers itself -- they belong to the engine, not the patchbay
     * -- so a channel pointing at one drops its output here and the caller
     * drains it. Only the per-sample path needs this; the block path adds
     * straight into the bus. */
    int32_t   mix_l[FM1_MIX_CHANS], mix_r[FM1_MIX_CHANS];
};

/* --- the sample line ------------------------------------------------------
 *
 * Bus units in, int16 out, scaled by four -- and SOFT clipped, not
 * saturated. The difference matters: a hard clip inside a feedback loop is
 * the comb's original fault, invisible in a rendered file and audible as
 * harshness.
 *
 * What that gives, measured in test_mix and not estimated here:
 *
 *     up to 2.0     exact
 *     3.0           2.87   (-0.4 dB)
 *     4.0           3.50   (-1.2 dB)
 *     above 6.0     4.00, the ceiling
 *
 * Four is "about 4.0 with four voices at full level", the figure this
 * header gives for the bus itself, so the line's ceiling and the bus's
 * realistic peak are the same number by construction. The knee between 2.0
 * and 4.0 is the price of two extra bits of resolution on every repeat,
 * which is the trade worth making on a tail you hear for thirty seconds.
 *
 * TRUNCATED TOWARD ZERO, which is neither of the two obvious choices and is
 * the only one that works here.
 *
 *   - A plain `>> 2` floors toward minus infinity. That is a half-LSB of DC,
 *     and a half-LSB of DC inside a feedback path is not a half-LSB any
 *     more: at 0.95 it accumulates twenty times over.
 *
 *   - Rounding to nearest has no DC, and AMPLIFIES small values. 2 and 3
 *     both round to 1, which unpacks to 4 -- so the quantiser's output can
 *     be twice its input. With feedback near 1 that is a limit cycle, and
 *     it was not a theoretical one: the reverb was measured idling at a
 *     constant 4 bus units for ever at DECAY 10, and GROWING from 30 to a
 *     steady 73 at DECAY 127. An impulse that gets louder is not a reverb.
 *
 * Truncating toward zero is symmetric, so there is no DC, and strictly
 * contracting -- |unpack(pack(x))| <= |x| for every x -- so anything
 * circulating below the LSB dies instead of sustaining. The dead zone it
 * leaves at zero is what buys that, and a dead zone 78 dB down is the
 * cheapest thing in this file.
 */
static inline int16_t fx_line_pack(int32_t x)
{
    int32_t q = x >= 0 ? x >> 2 : -((-x) >> 2);
    return (int16_t)fm1_soft_clip(q);
}

/* WHY THE REVERB DOES NOT USE ANY OF THIS.
 *
 * Two bits of resolution is a fair price on a delay, which re-quantises
 * once per repeat. The reverb re-quantises every line sixteen times a
 * second, and the tail has to fall sixty decibels while it does -- so the
 * quantiser is not a noise floor there, it is an energy sink, and all three
 * roundings were measured failing in a different direction:
 *
 *   round to nearest   limit cycle. DECAY 10 idled at a constant 4 bus
 *                      units for ever; DECAY 127 GREW from 30 to 73.
 *   truncate to zero   no cycle, and the 20-second setting fell silent in
 *                      1.8 -- the error is 2 units a sample against a tail
 *                      that sits near 90.
 *   error feedback     unbiased, no cycle, 5 seconds instead of 20. The
 *                      decay still accelerated as the tail got quiet,
 *                      which is the signature of a level-dependent sink.
 *
 * None of those is a rounding mistake; the LSB is simply too close to the
 * tail. So the reverb reads the SAME 32 KiB as int32 instead -- half as
 * many slots, full bus resolution, no packing in the loop at all. It costs
 * nothing, because the network fits in 8094 of the 8192 words available,
 * and the decay is then exactly what the feedback gain says it is.
 */

static inline int32_t fx_line_get(int16_t v) { return (int32_t)v << 2; }

/* Read `d_q8` samples back from `w`, interpolated between the two
 * neighbouring samples so a moving delay time glides rather than steps.
 *
 * The interpolation shift floors on negatives, which this file's own rules
 * normally forbid. It is left that way deliberately: the error is a quarter
 * of one line LSB, it does not accumulate -- nothing reads this value twice
 * -- and the chorus has interpolated exactly this way since it was written.
 * The pack above is the one in the feedback path, and that one rounds.
 */
static inline int32_t fx_line_read(const int16_t *line, uint32_t w, int32_t d_q8)
{
    uint32_t di = (uint32_t)(d_q8 >> 8), df = (uint32_t)(d_q8 & 0xFF);
    uint32_t r0, r1;
    int32_t  a, b;

    if (di > FM1_FX_LINE - 2u) di = FM1_FX_LINE - 2u;
    r0 = (w - di) & FM1_FX_LMASK;
    r1 = (r0 - 1u) & FM1_FX_LMASK;
    a = fx_line_get(line[r0]);
    b = fx_line_get(line[r1]);
    return a + (((b - a) * (int32_t)df) >> 8);
}

/* Halve, and quarter, without a floor. Used inside the reverb's loop, where
 * a shift's half-LSB would be multiplied by the feedback gain and come back
 * round again -- the same argument fx_line_pack makes, in a network that
 * circulates eight times as often. */
static inline int32_t fx_half(int32_t x)
{ return x >= 0 ? (x + 1) >> 1 : -((-x + 1) >> 1); }

/* How fast TIME glides, Q8 samples per sample. 32 is an eighth of a sample
 * per sample, so the repeats bend about two semitones while the knob is
 * moving and the whole range takes three seconds to cross. A full sample
 * per sample would be an octave. */
#define FM1_FX_DSLEW  32

/* The sample-and-hold increment for a Q8 knob position, interpolated inside
 * the step so SHIFT actually moves the rate rather than the byte. Same shape
 * and same argument as fm1_lfo_inc_q8. */
static inline uint32_t fm1_crush_inc_q8(int32_t q8)
{
    int32_t i, f;
    uint32_t a, b;

    if (q8 < 0) q8 = 0;
    if (q8 > (FM1_CRUSH_RATES - 1) << 8) q8 = (FM1_CRUSH_RATES - 1) << 8;
    i = q8 >> 8;
    f = q8 & 255;
    if (i >= FM1_CRUSH_RATES - 1 || !f) return fm1_crush_inc[i];
    a = fm1_crush_inc[i];
    b = fm1_crush_inc[i + 1];
    return a + (uint32_t)((((uint64_t)(b - a)) * (uint32_t)f) >> 8);
}

/* BITS -> quantiser step, in bus units.
 *
 * 2 bits at the bottom, 16 at the top, and 16 means a step of 1, which is
 * the bus's own resolution -- so BITS at 127 is exactly transparent rather
 * than nearly so. The reference is Q15, not the bus ceiling: a hot bus gets
 * MORE levels out of the same word length, which is what a real converter
 * does too (it clips, it does not rescale).
 *
 * The divide is 32-bit and runs when the knob moves, not per sample. */
static inline int32_t fm1_crush_step(uint8_t p2)
{
    int32_t bits = 2 + ((int32_t)(p2 & 127u) * 14) / 127;
    return (int32_t)1 << (16 - bits);
}

/* DECAY -> the feedback gain, Q12, with the Hadamard's 1/2 ALREADY FOLDED
 * IN -- so the matrix's two butterfly stages can be plain adds and the one
 * multiply per line does both jobs. The knob runs 0.30 to 0.98, which with
 * a mean line of 64 ms is a 0.4 s room at the bottom and a 22 s one at the
 * top. Above 0.98 the tail outlives any patch and the line's soft clip
 * becomes audible as the thing holding it back, which is not a reverb. */
static inline int32_t fm1_rv_gain(uint8_t p1)
{
    int32_t g_q12 = 1229 + ((int32_t)(p1 & 127u) * 2785) / 127;  /* .30 .. .98 */
    return g_q12 >> 1;
}

/* DAMP -> the one-pole coefficient in each line, Q12.
 *
 * 0 is 1.0 and is EXACTLY a wire, which is the whole point: this filter is
 * inside the feedback loop and anything less than unity is an attenuation
 * the player pays on every pass, twenty-four times a second. 127 is 0.2,
 * roughly a 1.4 kHz corner, which costs about 7 dB a pass -- a room full of
 * curtains, and the short end of the DECAY range whatever DECAY says. */
static inline int32_t fm1_rv_damp_a(uint8_t p2)
{
    return 4096 - ((int32_t)(p2 & 127u) * 3277) / 127;   /* 1.0 .. 0.2 */
}

static inline void fx_chan_init(fx_chan_t *c)
{
    c->type = FX_NONE;
    c->taps = 0;
    c->p1 = 64; c->p1_q8 = 64 << 8; c->p2 = 64;
    c->mix = 127;
    /* Primed so the FIRST sample latches. Starting at zero would hold the
     * initial cr_hold -- silence -- for up to 220 samples at the slowest
     * rate, which reads as the effect being broken for 5 ms every time it
     * is switched on. */
    c->cr_acc  = 0xFFFFu;
    c->cr_inc  = fm1_crush_inc[64];
    c->cr_step = fm1_crush_step(64);
    c->cr_hold[0] = c->cr_hold[1] = 0;
    for (uint32_t o = 0; o < FM1_NODE_OUTS; o++) {
        c->dest[o] = DEST_OFF;
        c->gain[o] = 127;
    }
    c->phase = 0;
    c->acc[0] = c->acc[1] = 0;
    fm1_tpt_init(&c->tpt[0]);
    fm1_tpt_init(&c->tpt[1]);

    c->d_q8 = c->d_tgt = fm1_fx_delay_q8(64 << 8);
    c->fb   = (64 * 122) / 127;
    fm1_tpt1_init(&c->damp);
    /* The repeats darken, at a corner that is not a knob.
     *
     * TIME and FEEDBACK are the two controls a delay cannot do without and
     * this channel only has two, so damping is a decision rather than a
     * parameter. Note 108 is 4186 Hz: the first repeat is barely touched
     * and the tenth is dark, which is the behaviour a long drone delay
     * wants -- an undamped tail at 0.95 feedback just gets louder and
     * grittier. A bright repeat is still reachable by pointing the channel
     * at a second one in HIGHPASS. */
    fm1_tpt1_set_pitch(&c->damp, 108 * 128);

    for (uint32_t i = 0; i < FM1_RV_LINES; i++) {
        c->rv_api[i] = 0;
        c->rv_i[i]   = 0;
        c->rv_damp[i].s = 0;
        fx_lp1_set(&c->rv_damp[i], fm1_rv_damp_a(64));
    }
    c->rv_g = fm1_rv_gain(64);

    /* 32 KiB a channel, cleared on every type change. State across a type
     * change is meaningless and a delay that switched on into whatever a
     * reverb left behind would replay it. */
    for (uint32_t i = 0; i < FM1_FX_LINE; i++) c->line.s16[i] = 0;
}

static inline void fx_rack_init(fx_rack_t *r)
{
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) fx_chan_init(&r->ch[i]);
    for (uint32_t i = 0; i < FM1_MIX_CHANS; i++) r->mix_l[i] = r->mix_r[i] = 0;
    r->cursor = 0;
}

static inline void fx_chan_set_type(fx_chan_t *c, uint8_t t)
{
    if (t >= FX_NTYPES || t == c->type) return;
    uint8_t p1 = c->p1, p2 = c->p2, mix = c->mix;
    /* The FRACTION of P1 survives too. It did not: fx_chan_init reset
     * p1_q8 to the default 64 << 8 while p1 was restored to whatever the
     * player had set, so after a type change the byte and the Q8 value the
     * engine actually reads disagreed. On the filters that went unnoticed
     * because set_type retunes from the byte and the next knob movement
     * overwrites p1_q8 from the slew accumulator anyway -- but it is the
     * fine-editing fault from bug family 2 sitting in wait. */
    int32_t p1_q8 = c->p1_q8;
    uint8_t dst[FM1_NODE_OUTS], gn[FM1_NODE_OUTS];
    uint32_t o;
    for (o = 0; o < FM1_NODE_OUTS; o++) { dst[o] = c->dest[o]; gn[o] = c->gain[o]; }
    fx_chan_init(c);            /* state across a type change is meaningless */
    c->type = t;
    c->taps = (uint8_t)(t == FX_CHORUS);
    c->p1 = p1; c->p1_q8 = p1_q8; c->p2 = p2; c->mix = mix;
    /* The cables survive a type change: where a channel goes is a patch
     * decision, not a property of what it happens to contain. */
    for (o = 0; o < FM1_NODE_OUTS; o++) { c->dest[o] = dst[o]; c->gain[o] = gn[o]; }
    if (t == FX_CRUSH) {
        /* Derived state follows the knobs across a type change, the same way
         * the filter's coefficients do below. fx_chan_init above reset them
         * to the DEFAULT 64, not to whatever p1/p2 were restored to. */
        c->cr_inc  = fm1_crush_inc_q8(c->p1_q8);
        c->cr_step = fm1_crush_step(c->p2);
    }
    if (t == FX_DELAY) {
        /* d_q8 is set, not slewed toward: there is nothing to glide from.
         * The line was just cleared, so a glide would only be audible as
         * the delay taking three seconds to find its time. */
        c->d_tgt = c->d_q8 = fm1_fx_delay_q8(c->p1_q8);
        c->fb    = ((int32_t)c->p2 * 122) / 127;
    }
    if (t == FX_VERB) {
        c->rv_g = fm1_rv_gain(c->p1);
        for (uint32_t i = 0; i < FM1_RV_LINES; i++)
            fx_lp1_set(&c->rv_damp[i], fm1_rv_damp_a(c->p2));
    }
    if (t == FX_LP || t == FX_HP) {
        for (int s = 0; s < 2; s++) {
            /* No mode to set: a trapezoidal SVF produces all three
             * responses from the same state, so LP against HP is chosen at
             * the output. Resonance BEFORE cutoff would be equivalent --
             * both setters re-solve the loop (fm1_tpt.h). */
            fm1_tpt_set_res(&c->tpt[s], c->p2);
            fm1_tpt_set_pitch(&c->tpt[s], (int32_t)c->p1 << 7);
        }
    }
}

/* Q8, so the rack's filter gets the same sub-step cutoff the voice filters
 * have. It is the same trapezoidal filter with the same interpolation
 * underneath; it was coarse only because fine editing had been written for
 * voice parameters and this one lives in the other table. */
static inline void fx_chan_set_p1_q8(fx_chan_t *c, int32_t q8)
{
    if (q8 < 0) q8 = 0;
    if (q8 > 127 << 8) q8 = 127 << 8;
    c->p1 = (uint8_t)(q8 >> 8);
    c->p1_q8 = q8;
    if (c->type == FX_LP || c->type == FX_HP)
        for (int s = 0; s < 2; s++)
            fm1_tpt_set_pitch(&c->tpt[s], q8 >> 1);
    else if (c->type == FX_CRUSH)
        c->cr_inc = fm1_crush_inc_q8(q8);
    else if (c->type == FX_DELAY)
        c->d_tgt = fm1_fx_delay_q8(q8);     /* d_q8 chases it, in fx_delay1 */
    else if (c->type == FX_VERB)
        c->rv_g = fm1_rv_gain(c->p1);
}
static inline void fx_chan_set_p1(fx_chan_t *c, uint8_t v)
{ fx_chan_set_p1_q8(c, (int32_t)v << 8); }

static inline void fx_chan_set_p2_q8(fx_chan_t *c, int32_t q8)
{
    if (q8 < 0) q8 = 0;
    if (q8 > 127 << 8) q8 = 127 << 8;
    c->p2 = (uint8_t)(q8 >> 8);
    if (c->type == FX_LP || c->type == FX_HP)
        for (int s = 0; s < 2; s++)
            fm1_tpt_set_res(&c->tpt[s], c->p2);
    else if (c->type == FX_CRUSH)
        c->cr_step = fm1_crush_step(c->p2);
    else if (c->type == FX_DELAY)
        c->fb = ((int32_t)c->p2 * 122) / 127;
    else if (c->type == FX_VERB)
        for (uint32_t i = 0; i < FM1_RV_LINES; i++)
            fx_lp1_set(&c->rv_damp[i], fm1_rv_damp_a(c->p2));
}
static inline void fx_chan_set_p2(fx_chan_t *c, uint8_t v)
{ fx_chan_set_p2_q8(c, (int32_t)v << 8); }

static inline void fx_chan_set_dest(fx_chan_t *c, uint8_t d)
{
    if (d < DEST_NDEST) c->dest[0] = d;
}

/* --- the effects ----------------------------------------------------------- */

/* Wavefolder. Drive, then reflect back into range instead of clipping -- a
 * clipper removes harmonics, a folder adds them, which is the point.
 *
 * Repeated reflection IS a triangle wave of period 4*32768, so it is computed
 * directly rather than iterated. The first version reflected in a loop capped
 * at four passes; that is correct for the drive range the knob can reach, and
 * wrong for anything louder -- a test at 3x drive on a +-4.0 bus walked
 * straight out of Q15, because it needed six. A bounded loop is a silent
 * wrong answer outside its bound and an ISR hang without one; this has
 * neither failure mode and is cheaper.
 *
 * The period is 2^17, so the wrap is a mask -- no division.
 *
 *   u in [0, 32768)        y = u            rising
 *   u in [32768, 98304)    y = 65536 - u    falling through zero
 *   u in [98304, 131072)   y = u - 131072   rising back to zero
 */
static inline int32_t fx_fold1(int32_t x, int32_t drive_q12, int32_t bias)
{
    x = (int32_t)(((int64_t)x * drive_q12) >> Q12_BITS);
    x += bias;

    uint32_t u = (uint32_t)x & 0x1FFFFu;
    int32_t  y;
    if (u < 32768u)      y = (int32_t)u;
    else if (u < 98304u) y = 65536 - (int32_t)u;
    else                 y = (int32_t)u - 131072;

    return y > Q15_ONE ? Q15_ONE : y;   /* the single peak code at +32768 */
}

/* Round to the nearest multiple of `step`, mid-tread.
 *
 * The half-step offset is not decoration. A plain floor-to-multiple is a
 * quantiser whose output is on average half a step BELOW its input, which at
 * 2 bits is a DC offset of a quarter of full scale -- a thump on every note
 * and a push into the limiter on one side only. Adding step/2 first centres
 * the ladder on zero, which costs one add.
 *
 * Done in unsigned so the mask is defined on negatives; the bit pattern is
 * the same floor-to-multiple either way, and the add above has already made
 * it a round. (fx_fold1 above masks the same way for the same reason.) */
static inline int32_t fx_quant(int32_t x, int32_t step)
{
    if (step <= 1) return x;        /* 16 bits: the bus's own resolution */
    return (int32_t)(((uint32_t)(x + (step >> 1))) & ~(uint32_t)(step - 1));
}

/* CRUSH, one sample. ONE worker, called by both the per-sample path and the
 * block path, so the two cannot drift apart -- which is the standing hazard
 * every time an effect is added here, and the reason dsp/host/fx_equiv.cc
 * exists at all. The chorus duplicates its loop in both paths and had to be
 * proved equivalent afterwards; this does not need proving. */
static inline void fx_crush1(fx_chan_t *c, int32_t il, int32_t ir,
                             int32_t *wl, int32_t *wr)
{
    c->cr_acc += c->cr_inc;
    if (c->cr_acc >= (1u << 16)) {
        c->cr_acc &= 0xFFFFu;       /* keep the remainder: the rate is fractional */
        c->cr_hold[0] = fx_quant(il, c->cr_step);
        c->cr_hold[1] = fx_quant(ir, c->cr_step);
    }
    *wl = c->cr_hold[0];
    *wr = c->cr_hold[1];
}

/* DELAY, one sample. Shared by both paths, like fx_crush1.
 *
 * PING-PONG, from ONE MONO LINE. The input is summed to mono and the
 * stereo comes out of two taps -- the left at the full time, the right at
 * half of it -- so echoes alternate ears every TIME/2. Two independent
 * stereo lines would have cost the same memory for half the time and
 * preserved an input image that a send effect does not have anyway: what
 * is routed here is usually already a submix.
 *
 * Feedback is taken from the LEFT tap only, so the repeat period is TIME
 * and the right tap is the bounce in between rather than a second,
 * competing echo train.
 */
static inline void fx_delay1(fx_chan_t *c, uint32_t w,
                             int32_t il, int32_t ir,
                             int32_t *wl, int32_t *wr)
{
    uint32_t lw = w & FM1_FX_LMASK;
    int32_t  tl, tr, fbk;

    /* Chase TIME. Done before the read so a knob movement is heard on the
     * sample it happens, and clamped onto the target rather than
     * oscillating around it. */
    if (c->d_q8 < c->d_tgt) {
        c->d_q8 += FM1_FX_DSLEW;
        if (c->d_q8 > c->d_tgt) c->d_q8 = c->d_tgt;
    } else if (c->d_q8 > c->d_tgt) {
        c->d_q8 -= FM1_FX_DSLEW;
        if (c->d_q8 < c->d_tgt) c->d_q8 = c->d_tgt;
    }

    tl = fx_line_read(c->line.s16, lw, c->d_q8);
    tr = fx_line_read(c->line.s16, lw, c->d_q8 >> 1);

    fbk = fm1_tpt1_lp(&c->damp, (tl * c->fb) >> 7);
    /* Mono in. The >> 1 floors on negatives for half a bus unit, which is
     * one part in 65536 and does NOT accumulate -- it is outside the loop,
     * the feedback path's rounding is in fx_line_pack. */
    c->line.s16[lw] = fx_line_pack(((il + ir) >> 1) + fbk);

    *wl = tl;
    *wr = tr;
}

/* The reverb's own ceiling. There is no packing in its loop, so nothing
 * else bounds it: this is what stops a runaway from wrapping int32 and
 * turning a scream into white noise. 4.0, matching what fx_line_pack
 * delivers for the delay, so the two effects clip at the same place --
 * and hard rather than soft, because reaching it at all means the patch
 * has already gone wrong. */
#define FM1_RV_CEIL  (4 * 32768)

static inline int32_t fx_rv_clamp(int32_t v)
{
    if (v >  FM1_RV_CEIL) return  FM1_RV_CEIL;
    if (v < -FM1_RV_CEIL) return -FM1_RV_CEIL;
    return v;
}

/* One Schroeder allpass of the diffusion chain. g is 1/2, so both
 * multiplies are fx_half and the whole stage is two adds and two memory
 * accesses. Single cursor: the read and the write are the same slot, which
 * is what makes the delay exactly L.
 *
 *     v = x + g*d        d = line[i]
 *     y = d - g*v        line[i] = v
 *
 * Y/X = (z^-L - g) / (1 - g z^-L): unity magnitude at every frequency, so
 * the chain smears the input in time without colouring it. That is the
 * difference between a reverb that starts with a cloud and one that starts
 * with an audible slap.
 */
static inline int32_t fx_rv_ap(fx_chan_t *c, uint32_t n, int32_t x)
{
    uint32_t p = (uint32_t)FX_RV_APB[n] + c->rv_api[n];
    int32_t  d = c->line.s32[p];
    int32_t  v = x + fx_half(d);

    c->line.s32[p] = fx_rv_clamp(v);
    if (++c->rv_api[n] >= FX_RV_APL[n]) c->rv_api[n] = 0;
    return d - fx_half(v);
}

/* Feedback gain. Q12 and rounded symmetrically, for the reason fx_half
 * gives: this runs once per line per sample inside the loop. */
static inline int32_t fx_rv_scale(int32_t h, int32_t g_q12)
{
    int32_t p = h * g_q12;
    return p >= 0 ? (p + 2048) >> 12 : -((-p + 2048) >> 12);
}

/* REVERB, one sample. Shared by both paths, like fx_crush1 and fx_delay1. */
static inline void fx_rv1(fx_chan_t *c, int32_t il, int32_t ir,
                          int32_t *wl, int32_t *wr)
{
    int32_t d[FM1_RV_LINES];
    int32_t a, b, e, f, in;
    uint32_t n;

    /* Mono in, diffused, then quartered. The quarter is a LEVEL decision
     * and not arbitrary: four lines fed the same signal through an
     * orthonormal matrix settle at about in/sqrt(1-g^2) each, and the
     * stereo output is the difference of two of them -- so at a mid decay
     * the wet would come out three times louder than what went in. A
     * reverb whose wet is hotter than its dry is a reverb nobody can set
     * with the MIX knob. */
    in = fx_half(il + ir);
    for (n = 0; n < FM1_RV_LINES; n++) in = fx_rv_ap(c, n, in);
    in = fx_half(fx_half(in));

    for (n = 0; n < FM1_RV_LINES; n++)
        d[n] = fx_lp1_tick(&c->rv_damp[n],
                           c->line.s32[FX_RV_B[n] + c->rv_i[n]]);

    /* The 4x4 Hadamard as two butterfly stages. No multiplies, and the 1/2
     * it needs to be orthonormal is already inside rv_g -- which is why
     * fm1_rv_gain ends in a shift. */
    a = d[0] + d[1]; b = d[0] - d[1];
    e = d[2] + d[3]; f = d[2] - d[3];

    c->line.s32[FX_RV_B[0] + c->rv_i[0]] = fx_rv_clamp(fx_rv_scale(a + e, c->rv_g) + in);
    c->line.s32[FX_RV_B[1] + c->rv_i[1]] = fx_rv_clamp(fx_rv_scale(b + f, c->rv_g) + in);
    c->line.s32[FX_RV_B[2] + c->rv_i[2]] = fx_rv_clamp(fx_rv_scale(a - e, c->rv_g) + in);
    c->line.s32[FX_RV_B[3] + c->rv_i[3]] = fx_rv_clamp(fx_rv_scale(b - f, c->rv_g) + in);

    for (n = 0; n < FM1_RV_LINES; n++)
        if (++c->rv_i[n] >= FX_RV_L[n]) c->rv_i[n] = 0;

    /* Crossed pairs, so the two sides share no line and decorrelate. */
    *wl = d[0] - d[3];
    *wr = d[1] - d[2];
}

static inline void fx_chan_tick(fx_chan_t *c, uint32_t w,
                                int32_t il, int32_t ir,
                                int32_t *ol, int32_t *orr)
{
    int32_t wl = il, wr = ir;

    switch (c->type) {
    case FX_CHORUS: {
        /* Two taps 90 degrees apart, which is what makes it stereo without a
         * second LFO. p1 is rate, p2 is depth. */
        /* One phase cycle is 2^32, so Hz = inc * 44100 / 2^32 and one hertz
         * is 97391. The old constants -- 200000 + p1*26000 -- were therefore
         * 2.05 Hz to 35.96 Hz, not the 0.05..0.8 the comment claimed: forty
         * times too fast, with the DEFAULT p1 of 64 landing on 19.1 Hz. At
         * that rate the delay sweeps its whole range in 26 ms and reverses
         * hard at each apex, which is a warble, not a chorus.
         *
         * rings/dsp/fx/chorus.h runs its two LFOs at 0.184 and 0.239 Hz. */
        uint32_t inc = 4870u + (uint32_t)c->p1 * 575u;       /* 0.05..0.8 Hz */
        c->phase += inc;

        int32_t depth = (int32_t)c->p2;                      /* 0..127 */
        for (int s = 0; s < 2; s++) {
            uint32_t ph = c->phase + (s ? 0x40000000u : 0u); /* +90 degrees */
            uint32_t p16 = ph >> 16;                         /* 0..65535 */
            int32_t  tri = (int32_t)(p16 < 32768u ? p16 : 65535u - p16);

            /* 4..20 ms of delay, modulated. Q8 for a fractional tap. */
            int32_t d_q8 = (180 << 8) + ((tri * depth * 3) >> 8);
            uint32_t di = (uint32_t)(d_q8 >> 8), df = (uint32_t)(d_q8 & 0xFF);
            uint32_t base = s ? FM1_FX_CSIDE : 0u;
            if (di > FM1_FX_CWIN - 2u) di = FM1_FX_CWIN - 2u;

            {
            /* The chorus keeps its own small window at the bottom of the
             * shared line, and the right side at the midpoint. Its taps are
             * 20 ms and the line is 371, so masking to FM1_FX_CWIN costs it
             * nothing and leaves the rest for the delay. */
            uint32_t r0 = (w - di) & FM1_FX_CMASK;
            uint32_t r1 = (r0 - 1u) & FM1_FX_CMASK;
            int32_t a = fx_line_get(c->line.s16[base + r0]);
            int32_t b = fx_line_get(c->line.s16[base + r1]);
            int32_t v = a + (((b - a) * (int32_t)df) >> 8);
            if (s) wr = v; else wl = v;
            }
        }
        break;
    }
    case FX_FOLD: {
        int32_t drive = Q12_ONE + (int32_t)c->p1 * 24;       /* 1.0 .. ~1.75x */
        int32_t bias  = ((int32_t)c->p2 - 64) * 64;
        wl = fx_fold1(il, drive, bias);
        wr = fx_fold1(ir, drive, bias);
        break;
    }
    case FX_WIDTH: {
        /* Mid/side. p1 = 0 is mono, 64 is unchanged, 127 is about 2x wide.
         * The side gain is p1/64, so 64 maps to exactly 1.0 -- an earlier
         * `* 2` here made the centre detent 2x wide, which the unity test
         * caught. */
        int32_t m  = (il + ir) >> 1;
        int32_t sd = (il - ir) >> 1;
        sd = (sd * (int32_t)c->p1) >> 6;
        wl = m + sd;
        wr = m - sd;
        break;
    }
    case FX_LP: case FX_HP:
        /* SCALED INTO THE FILTER'S RANGE, AND BACK OUT.
         *
         * braids::Svf clamps its own integrators to int16 (CLIP in svf.h),
         * but this bus deliberately carries FM1_FX_CEIL = 8.0 -- four voices
         * at full level reach 4.0 and the headroom is the whole point of the
         * int32 bus. So the filter saturated at an eighth of what it was
         * handed: an 18 dB hard clip, inside the loop, before any output
         * gain, on a channel the panel calls LOWPASS.
         *
         * That is verbatim the lesson this file already records for the comb
         * at the top of the header -- "it saturated INSIDE the loop, before
         * any output gain, so it never showed as clipping in a rendered
         * file" -- and then repeats two lines later. */
        /* No >> 3 and << 3 any more. That scaling was there because
         * braids::Svf clamps its integrators to int16 while this bus
         * deliberately carries up to 8.0 -- an 18 dB hard clip inside the
         * loop on a channel the panel calls LOWPASS. fm1_tpt_t clamps at
         * 1 << 28 and runs the signal three bits hot internally, so the
         * headroom the bus exists to provide survives the filter. */
        {
            fm1_tpt_out_t a = fm1_tpt_tick(&c->tpt[0], il);
            fm1_tpt_out_t b = fm1_tpt_tick(&c->tpt[1], ir);
            wl = (c->type == FX_LP) ? a.lp : a.hp;
            wr = (c->type == FX_LP) ? b.lp : b.hp;
        }
        break;
    case FX_CRUSH:
        fx_crush1(c, il, ir, &wl, &wr);
        break;
    case FX_DELAY:
        fx_delay1(c, w, il, ir, &wl, &wr);
        break;
    case FX_VERB:
        fx_rv1(c, il, ir, &wl, &wr);
        break;
    default:
        break;      /* FX_NONE: the channel is a wire, wet is dry */
    }

    /* The chorus's window is written with the DRY input, always -- so a
     * channel switched on mid-patch reads recent audio rather than silence,
     * or whatever was sitting in it a minute ago. The delay writes its own
     * line inside fx_delay1, because what it stores is not the dry input:
     * it is the input plus the damped feedback, which is the loop. */
    if (c->taps) {
        uint32_t cw = w & FM1_FX_CMASK;
        c->line.s16[cw] = fx_line_pack(il);
        c->line.s16[FM1_FX_CSIDE + cw] = fx_line_pack(ir);
    }

    if (c->mix >= 127) { *ol = wl; *orr = wr; return; }
    *ol  = il + (((wl - il) * (int32_t)c->mix) >> 7);
    *orr = ir + (((wr - ir) * (int32_t)c->mix) >> 7);
}

static inline int32_t fx_clamp(int32_t v)
{
    if (v >  FM1_FX_CEIL) return  FM1_FX_CEIL;
    if (v < -FM1_FX_CEIL) return -FM1_FX_CEIL;
    return v;
}

/* Deposit a stereo sample at `dest`.
 *
 * `in` holds the per-channel input buffers for THIS sample, so a forward
 * cable (to a channel not yet visited) arrives with no delay. A backward or
 * self cable goes to the channel's accumulator instead, where it waits for
 * the next sample. `out` is the master bus.
 */
static inline void fx_deposit(fx_rack_t *r, uint8_t dest, uint32_t visiting,
                              int32_t *in_l, int32_t *in_r,
                              int32_t l, int32_t rr,
                              int32_t *out_l, int32_t *out_r)
{
    if (dest == DEST_OFF) return;
    if (dest == DEST_OUT) { *out_l += l; *out_r += rr; return; }

    if (DEST_IS_MIX(dest)) {
        uint32_t m = DEST_MIX_IDX(dest);
        r->mix_l[m] = fx_clamp(r->mix_l[m] + l);
        r->mix_r[m] = fx_clamp(r->mix_r[m] + rr);
        return;
    }
    if (!DEST_IS_FX(dest)) return;
    {
    uint32_t t = DEST_FX_IDX(dest);

    if (t > visiting) {                 /* forward: same sample */
        in_l[t] += l;
        in_r[t] += rr;
    } else {                            /* backward or self: next sample */
        r->ch[t].acc[0] = fx_clamp(r->ch[t].acc[0] + l);
        r->ch[t].acc[1] = fx_clamp(r->ch[t].acc[1] + rr);
    }
    }
}

/* One sample through the patchbay.
 *
 * `in_l`/`in_r` carry what the voices routed to each channel this sample, and
 * are consumed here. `out_l`/`out_r` already hold whatever the voices sent
 * straight to OUT, and receive everything the channels send there.
 */
/* `act` lists the PLUGGED channels, in ascending index order, gathered once
 * per block by the caller. Walking all four here instead cost about 50,000
 * cycles a block with a single effect patched -- three quarters of the work
 * being done to discover there was nothing to do.
 *
 * The indices in `act` are absolute, which matters: forward versus backward
 * is decided by channel NUMBER, not by position in this list, so the
 * one-sample rule stays what the panel says it is even when the channels in
 * between are unplugged.
 */
/* --- the fast path: a whole block, one channel at a time -----------------
 *
 * Everything above is evaluated per SAMPLE so that a cable pointing BACKWARD
 * becomes a one-sample feedback loop rather than a 5.8 ms slapback. That is
 * the right default and it is what makes the patchbay a patchbay.
 *
 * It is also expensive, and most patches never use it. A cable pointing
 * FORWARD "lands in its target's accumulator before that target runs, so it
 * arrives the same sample with no delay at all" -- which means that for a
 * purely forward graph, per-sample and per-block produce the SAME SAMPLES.
 * No feedback, no state crossing between channels, nothing to interleave.
 *
 * What the per-sample form costs for that unused generality, measured on
 * pi32v2: switching on one channel of FX_WIDTH -- four adds and two shifts
 * per sample -- cost 29,743 cycles, 2.0% of the audio budget. The mid/side
 * arithmetic is perhaps 1,500 of that. The rest is the accumulate loop,
 * fx_rack_sample, two clamps, four accumulator stores, a switch on the type
 * and fx_deposit, all behind pointers, 256 times over.
 *
 * So: detect a backward cable, and only pay for the interleave when one
 * exists. One loop per type with the state in locals, as the voice filter
 * does and for the same reason.
 */
static inline int fx_rack_has_feedback(const fx_rack_t *r,
                                       const uint8_t *act, uint32_t n_act)
{
    for (uint32_t k = 0; k < n_act; k++)
        for (uint32_t o = 0; o < FM1_NODE_OUTS; o++) {
            uint8_t d = r->ch[act[k]].dest[o];
            if (DEST_IS_FX(d) && DEST_FX_IDX(d) <= act[k])
                return 1;               /* backward, or pointing at itself */
        }
    return 0;
}

/* One channel, n stereo frames, IN PLACE. `w0` is the delay cursor at the
 * first frame; only the chorus reads it. */
static inline void fx_chan_block(fx_chan_t *c, uint32_t w0,
                                 int32_t *buf, uint32_t n)
{
    const int32_t mix = (int32_t)c->mix;

    /* Anything a backward cable left behind lands on the first frame. In a
     * forward-only graph this is always zero; it is here so that switching a
     * cable from backward to forward cannot strand a sample in the
     * accumulator. */
    if (c->acc[0] | c->acc[1]) {
        buf[0] = fx_clamp(buf[0] + c->acc[0]);
        buf[1] = fx_clamp(buf[1] + c->acc[1]);
        c->acc[0] = c->acc[1] = 0;
    }

    if (c->type == FX_NONE) return;     /* a wire: wet IS dry */

    /* The dry/wet blend is the same three lines in every loop below. Kept as
     * a macro rather than a call so the state stays in registers, which is
     * the entire point of processing a block at a time. */
#define FX_BLK(...)                                                        \
    for (uint32_t i = 0; i < n; i++) {                                      \
        int32_t il = fx_clamp(buf[2 * i]), ir = fx_clamp(buf[2 * i + 1]);   \
        int32_t wl, wr;                                                     \
        __VA_ARGS__                                                         \
        if (mix >= 127) { buf[2 * i] = wl; buf[2 * i + 1] = wr; }           \
        else {                                                              \
            buf[2 * i]     = il + (((wl - il) * mix) >> 7);                 \
            buf[2 * i + 1] = ir + (((wr - ir) * mix) >> 7);                 \
        }                                                                   \
    }

    switch (c->type) {
    case FX_WIDTH: {
        const int32_t p1 = (int32_t)c->p1;
        FX_BLK({
            int32_t m = (il + ir) >> 1, sd = ((il - ir) >> 1);
            sd = (sd * p1) >> 6;
            wl = m + sd; wr = m - sd;
        })
        break;
    }
    case FX_FOLD: {
        const int32_t drive = Q12_ONE + (int32_t)c->p1 * 24;
        const int32_t bias  = ((int32_t)c->p2 - 64) * 64;
        FX_BLK({ wl = fx_fold1(il, drive, bias); wr = fx_fold1(ir, drive, bias); })
        break;
    }
    /* No local copies of the accumulator and the held sample: the state is
     * four words and the loop is an add, a compare and two masks, so there
     * is nothing here for a register copy to save -- and sharing fx_crush1
     * with the per-sample path is worth more than the saving would be. */
    case FX_CRUSH:
        FX_BLK({ fx_crush1(c, il, ir, &wl, &wr); })
        break;
    /* Same argument as CRUSH, more strongly: the delay's state is a 32 KiB
     * buffer that cannot live in registers whatever this loop does, so
     * there is nothing to win by writing it twice. `w0 + i` is the cursor
     * at this frame, masked inside fx_delay1. */
    case FX_DELAY:
        FX_BLK({ fx_delay1(c, w0 + i, il, ir, &wl, &wr); })
        break;
    /* The reverb carries its own eight cursors, so unlike the delay and the
     * chorus it does not look at w0 at all. */
    case FX_VERB:
        FX_BLK({ fx_rv1(c, il, ir, &wl, &wr); })
        break;
    case FX_LP: case FX_HP: {
        fm1_tpt_t s0 = c->tpt[0], s1 = c->tpt[1];
        const int lp = (c->type == FX_LP);
        FX_BLK({
            fm1_tpt_out_t a = fm1_tpt_tick(&s0, il);
            fm1_tpt_out_t b = fm1_tpt_tick(&s1, ir);
            wl = lp ? a.lp : a.hp;
            wr = lp ? b.lp : b.hp;
        })
        c->tpt[0] = s0; c->tpt[1] = s1;
        break;
    }
    case FX_CHORUS: {
        const uint32_t inc   = 4870u + (uint32_t)c->p1 * 575u;
        const int32_t  depth = (int32_t)c->p2;
        uint32_t phase = c->phase;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t w = (w0 + i) & FM1_FX_CMASK;
            int32_t il = fx_clamp(buf[2 * i]), ir = fx_clamp(buf[2 * i + 1]);
            int32_t wl = il, wr = ir;
            phase += inc;
            for (int sd = 0; sd < 2; sd++) {
                uint32_t ph  = phase + (sd ? 0x40000000u : 0u);
                uint32_t p16 = ph >> 16;
                int32_t  tri = (int32_t)(p16 < 32768u ? p16 : 65535u - p16);
                int32_t  d_q8 = (180 << 8) + ((tri * depth * 3) >> 8);
                uint32_t di = (uint32_t)(d_q8 >> 8), df = (uint32_t)(d_q8 & 0xFF);
                uint32_t base = sd ? FM1_FX_CSIDE : 0u;
                uint32_t r0, r1;
                int32_t a, b, v;
                if (di > FM1_FX_CWIN - 2u) di = FM1_FX_CWIN - 2u;
                r0 = (w - di) & FM1_FX_CMASK;
                r1 = (r0 - 1u) & FM1_FX_CMASK;
                a = fx_line_get(c->line.s16[base + r0]);
                b = fx_line_get(c->line.s16[base + r1]);
                v = a + (((b - a) * (int32_t)df) >> 8);
                if (sd) wr = v; else wl = v;
            }
            c->line.s16[w] = fx_line_pack(il);  /* the DRY input, as the per-sample path */
            c->line.s16[FM1_FX_CSIDE + w] = fx_line_pack(ir);
            if (mix >= 127) { buf[2 * i] = wl; buf[2 * i + 1] = wr; }
            else {
                buf[2 * i]     = il + (((wl - il) * mix) >> 7);
                buf[2 * i + 1] = ir + (((wr - ir) * mix) >> 7);
            }
        }
        c->phase = phase;
        break;
    }
    default:
        break;
    }
#undef FX_BLK
}

static inline void fx_rack_sample(fx_rack_t *r, uint32_t w,
                                  const uint8_t *act, uint32_t n_act,
                                  int32_t *in_l, int32_t *in_r,
                                  int32_t *out_l, int32_t *out_r)
{
    for (uint32_t k = 0; k < n_act; k++) {
        uint32_t n = act[k];
        fx_chan_t *c = &r->ch[n];

        int32_t il = fx_clamp(in_l[n] + c->acc[0]);
        int32_t ir = fx_clamp(in_r[n] + c->acc[1]);
        in_l[n] = in_r[n] = 0;
        c->acc[0] = c->acc[1] = 0;

        int32_t ol, orr;
        fx_chan_tick(c, w, il, ir, &ol, &orr);
        for (uint32_t o = 0; o < FM1_NODE_OUTS; o++) {
            int32_t g = (int32_t)c->gain[o];
            if (c->dest[o] == DEST_OFF || g == 0) continue;
            fx_deposit(r, c->dest[o], n, in_l, in_r,
                       g >= 127 ? ol  : (ol  * g) >> 7,
                       g >= 127 ? orr : (orr * g) >> 7,
                       out_l, out_r);
        }
    }
}

/* Gather the plugged channels. Returns how many, and fills `act`. */
static inline uint32_t fx_rack_active(const fx_rack_t *r, uint8_t *act)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) {
        uint32_t o;
        for (o = 0; o < FM1_NODE_OUTS; o++)
            if (r->ch[i].dest[o] != DEST_OFF) { act[n++] = (uint8_t)i; break; }
    }
    return n;
}

}  // namespace fm1

#endif /* FM1_RACK_H */
