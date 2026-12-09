/* SPDX-License-Identifier: MIT
 *
 * WHAT A NUMERIC DISPLAY KIND IS WORTH, AS A NUMBER.
 *
 * `fm1_enum.h` answers "what is step 4 of SOURCE CALLED". This answers the
 * other half of the same complaint: what is step 72 of F1 CUT WORTH. The
 * interface is 0..127 almost everywhere, and a bare `072` is the knob reading
 * its own position back.
 *
 * THE PANEL HAS ALWAYS KNOWN. `ui_fmt` prints 1.2 kHz, 540 ms, 0.21 Hz,
 * -12 cents. What it could not do was say so to anybody else: the knob-to-
 * hertz map is `fm1_lfo_mhz[]`, the crush rates are `fm1_crush_hz[]`, the
 * delay times are `fm1_fx_delay_tab[]`, the reverb's decay is
 * `fm1_rv_rt60_cs()`, and a host that wanted to print what the instrument
 * prints had to carry a copy of all four. A mirrored table is precisely what
 * the descriptor protocol exists to delete, and a wrong number is worse than
 * no number: "540 ms" that is really 118 ms is a lie with a unit on it.
 *
 * SO THERE IS ONE FUNCTION AND BOTH ASK IT. `firmware/src/ui.c` formats from
 * `fm1_quant_at` / `fm1_quant_q8`; `firmware/src/bridge.c` ships the same
 * values as `05` VSET records. The screen and the wire are one lookup, which
 * is the rule the thirteen label-array cases were deleted to establish.
 *
 * --- WHAT A VALUE IS -------------------------------------------------------
 *
 * A SCALED INTEGER IN A CANONICAL UNIT, plus the unit's name and how many
 * decimal places the scaling is worth:
 *
 *     shown = fm1_quant_at(...) / 10^dec, followed by `unit`
 *
 * So K_HZ is milli-hertz with `dec` 3 and unit "Hz"; 1,046,500 is 1046.500 Hz
 * and whether a host writes that "1.0 kHz" or "1046 Hz" is a printf choice,
 * not data. The device does not ship strings for these: 128 four-character
 * strings is more bytes and less use than 128 integers, and a number can be
 * drawn as a slider, compared, and automated.
 *
 * THE SCALE IS CHOSEN SO THAT INTERPOLATION IN IT IS THE PANEL'S OWN
 * ARITHMETIC, which is the whole reason the units differ from the obvious
 * ones. Envelope times are MICROseconds and not milliseconds, because
 * `fm1_env_ms[]` is whole milliseconds and the fine layer moves a reading
 * between two of them -- `ui_ms` has always scaled to thousandths before
 * interpolating, and a host handed whole milliseconds could not reproduce
 * "1.133ms". Filter cutoffs are milli-hertz for the same reason: the Q8
 * accumulator resolves 1/128 of a semitone, which at 1 kHz is half a hertz.
 *
 * --- WHAT NEEDS A CONTEXT --------------------------------------------------
 *
 * Three of the fifteen are not a function of the knob alone, and `ctx` is
 * how they are told:
 *
 *   K_RVSEC   the reverb's DECAY is a time only once you know the ROOM. The
 *             four rooms' loops differ by 2.7x and their RT60s by sixteen --
 *             the same knob is 17.8 s in ROOM and 54.9 in HALL. `ctx` is the
 *             room, and this is the one set that is a SNAPSHOT: it carries
 *             FM1_QF_DYNAMIC and a host must re-read it when ROOM moves.
 *   K_MS      HOLD is not timed like ATTACK, DECAY and RELEASE. Those settle
 *             exponentially, about 4.6 time constants, which is what
 *             `fm1_env_ms[]` holds; HOLD is a plain sample counter exactly
 *             ONE time constant long. `ctx` is 0 for a settle and 1 for a
 *             hold, and `fm1_quant_ms_ctx` is how a caller decides -- by
 *             scope and index, so the four MODULATION envelopes' HOLD knobs
 *             get the right answer too. `ui_fmt` used to ask `id == P_HOLD`,
 *             a VOICE index, which was false for all four of them.
 *   K_CENTS   measured from the control's own DEFAULT, because the centre of
 *   K_OCT     a centred control is where its detent is. `ctx` is that
 *             default. The wire sends one table per kind rather than one per
 *             control, so test_blocks.cc asserts the two kinds have one
 *             centre each across all 498 parameters.
 *
 * Everything else is context-free and `ctx` is ignored.
 *
 * --- WHAT IS NOT IN HERE ---------------------------------------------------
 *
 * K_NUM is a plain step count and needs nothing. The ENUMERATIONS belong to
 * `fm1_enum.h` and a kind may not be in both -- test_blocks.cc checks that
 * the two partition. K_ROOM, K_FXPOLE and K_DMODE are 0..127 knobs that print
 * one of a handful of words with nothing continuous behind the word, so they
 * are deliberately neither: a host shows the number, which is what the
 * control is.
 *
 * K_RATIO is declared in `fm1_params.h` and used by no parameter, so there is
 * nothing to convert and no conversion is invented here. The day a control
 * declares it, test_blocks.cc fails rather than letting it ship as an integer.
 */
#ifndef FM1_QUANT_H
#define FM1_QUANT_H

#include "fm1_params.h"
#include "fm1_env.h"        /* fm1_env_a, FM1_ENV_ONE, fm1_env_curve_signed */
#include "fm1_lfo.h"        /* fm1_lfo_mhz, FM1_LFO_SLEW_MPCT */
#include "fm1_route.h"      /* fm1_crush_hz, fm1_rv_rt60_cs, FM1_RV_PRE_MS */
#include "fm1_tpt.h"        /* FM1_TPT_CUT_OFFSET */
#include "../shared/fm1_delay_table.h"

/* FLAGS, and all three reach the wire.
 *
 * SIGNED and INTERP are properties of the kind; DYNAMIC is the contract
 * BR_EF_DYNAMIC already states for a label set whose members follow the
 * loaded TYPEs -- re-read rather than cache. */
#define FM1_QF_DYNAMIC  0x01u   /* the values depend on the patch, not only
                                 * on the knob: a snapshot, not a constant */
#define FM1_QF_INTERP   0x02u   /* the Q8 fine layer interpolates linearly
                                 * between adjacent entries, which is what
                                 * `fm1_quant_q8` does and what a host must */
#define FM1_QF_SIGNED   0x04u   /* values may be negative */

typedef struct {
    const char *unit;   /* "Hz", "ms", "%", "C", "oct", "s", "bit", "" */
    uint8_t     dec;    /* shown = value / 10^dec */
    uint8_t     flags;
} fm1_quant_t;

/* IS THIS KIND A QUANTITY, and in what. 0 for a kind that is not.
 *
 * The unit is for a HOST, not for the panel: the knob column is seven
 * characters and cannot spell "oct" beside a signed number, which is why
 * K_OCT prints bare on the device and still ships its unit here. */
static inline int fm1_quant_of(uint8_t kind, fm1_quant_t *q)
{
    switch (kind) {
    /* The knob's own position as a percentage, truncated exactly as the
     * panel truncates it -- v * 100 / 127, which is 0, 0, 1, 2 ... and not
     * a rounded sweep a host would compute differently. */
    case K_PCT:   q->unit = "%";   q->dec = 0; q->flags = 0; break;
    /* TENTHS of a step, so the fine layer has somewhere to go: the panel
     * prints "+7.5" from the same number. Centred on 64, which is a
     * constant here and not the control's default -- `ui_fmt` has always
     * printed `v - 64` for K_BIP whatever the default was. */
    case K_BIP:   q->unit = "";    q->dec = 1;
                  q->flags = FM1_QF_SIGNED | FM1_QF_INTERP; break;
    /* TENTHS of a cent. A number with a unit attached is a promise: DETUNE
     * once read +63 while the oscillator moved 49, which is where the unit
     * came from in the first place. */
    case K_CENTS: q->unit = "C";   q->dec = 1;
                  q->flags = FM1_QF_SIGNED | FM1_QF_INTERP; break;
    case K_OCT:   q->unit = "oct"; q->dec = 0;
                  q->flags = FM1_QF_SIGNED; break;
    case K_HZ:    q->unit = "Hz";  q->dec = 3; q->flags = FM1_QF_INTERP; break;
    case K_MS:    q->unit = "ms";  q->dec = 3; q->flags = FM1_QF_INTERP; break;
    case K_RATE:  q->unit = "Hz";  q->dec = 3; q->flags = FM1_QF_INTERP; break;
    case K_DMS:   q->unit = "ms";  q->dec = 3; q->flags = FM1_QF_INTERP; break;
    /* No fine layer behind any of these -- the panel formats them from the
     * byte, so interpolating would publish a resolution the instrument does
     * not have. */
    case K_SRATE: q->unit = "Hz";  q->dec = 0; q->flags = 0; break;
    case K_BITS:  q->unit = "bit"; q->dec = 0; q->flags = 0; break;
    case K_RVMS:  q->unit = "ms";  q->dec = 0; q->flags = 0; break;
    case K_SLEW:  q->unit = "%";   q->dec = 3; q->flags = 0; break;
    /* The envelope curve, signed: 0 is the straight line, positive is
     * exponential and negative logarithmic. The panel spells the direction
     * -- "EXP 63", "LOG 63", "LIN" -- because a word says what the segment
     * DOES where a sign only says which way the knob went. That spelling is
     * presentation; this is the number under it. */
    case K_CURVE: q->unit = "";    q->dec = 0;
                  q->flags = FM1_QF_SIGNED; break;
    /* CENTISECONDS, and the only one that reads a neighbour. */
    case K_RVSEC: q->unit = "s";   q->dec = 2;
                  q->flags = FM1_QF_DYNAMIC; break;
    default:      return 0;
    }
    return 1;
}

/* SAMPLES TO MICRO-MILLISECONDS, without overflowing and without a 64-bit
 * divide: um = samples * 1e6 / 44100 = samples * 10000 / 441, split so the
 * product never leaves uint32 (32 s is 1.4 M samples, and 1.4e6 * 10000 would
 * not fit). Exactly floor(samples * 10000 / 441). */
static inline uint32_t fm1_samples_um(uint32_t samples)
{
    return (samples / 441u) * 10000u + ((samples % 441u) * 10000u) / 441u;
}

/* MILLI-HERTZ AT A WHOLE MIDI NOTE.
 *
 * The filter knob is a MIDI note PLUS FM1_TPT_CUT_OFFSET -- fm1_tpt_table.h
 * is indexed by knob position and tuned eight semitones above the note that
 * position used to mean, so that a fully open lowpass is genuinely open. The
 * offset lives in the table, so this is only the SCREEN and the WIRE agreeing
 * with the filter; nothing in the signal path knows about it.
 *
 * Every K_HZ parameter is tuned through fm1_tpt -- the two voice cutoffs, the
 * three EQ bands and the rack's filters -- so they all shift together and
 * none of them needs a special case. */
static inline uint32_t fm1_note_mhz(int32_t note)
{
    static const uint16_t kSemi[12] = {        /* 2^(n/12) in Q12 */
        4096, 4339, 4596, 4868, 5157, 5462,
        5786, 6129, 6492, 6877, 7286, 7719
    };
    int32_t  semis = note - 69;
    int32_t  oct = semis / 12, rem = semis % 12;
    uint32_t hzm;

    if (rem < 0) { rem += 12; oct -= 1; }
    hzm = (440000u * (uint32_t)kSemi[rem]) >> 12;    /* milli-Hz at 2^0 */
    if (oct >= 0) { if (oct > 6)   oct = 6;   hzm <<= (uint32_t)oct; }
    else          { if (oct < -12) oct = -12; hzm >>= (uint32_t)(-oct); }
    return hzm;
}

/* IS THIS K_MS CONTROL A HOLD?
 *
 * Asked by scope and flat index rather than by a single id compare, because
 * there are FIVE hold knobs on the instrument and only one of them is
 * P_HOLD: the VCA envelope's, plus one per modulation envelope. */
static inline uint8_t fm1_quant_ms_ctx(int voice_scope, uint16_t idx)
{
    /* GLIDE JOINS HOLD, and for the same reason: both are a stated length,
     * not a settle. A glide crosses the interval in this many milliseconds
     * and stops; nothing about it is asymptotic, so reading it against the
     * 4.6-time-constant table would print a number the instrument never
     * takes. */
    if (voice_scope) return (uint8_t)(idx == (uint16_t)P_HOLD
                                      || idx == (uint16_t)P_GLIDE);
    if (idx >= (uint16_t)G_EN_BASE) {
        uint16_t off = (uint16_t)(idx - (uint16_t)G_EN_BASE);
        if (off < (uint16_t)(FM1_MOD_ENVS * G_EN_STRIDE))
            return (uint8_t)((off % (uint16_t)G_EN_STRIDE)
                             == (uint16_t)G_EN_HOLD);
    }
    return 0;
}

/* THE VALUE AT A WHOLE KNOB POSITION, in the kind's canonical unit.
 *
 * Every line below reads the table or the expression THE ENGINE RUNS ON.
 * None of them is a second copy of a mapping: `fm1_lfo_mhz` is what the
 * generator shipped beside `fm1_lfo_inc`, `fm1_crush_hz` beside
 * `fm1_crush_inc`, and `fm1_fx_delay_tab` is the delay's own table read at
 * the anchor `fm1_fx_delay_q8` interpolates from. */
static inline int32_t fm1_quant_at(uint8_t kind, uint8_t ctx, uint8_t v)
{
    uint32_t k = (uint32_t)v & 127u;

    switch (kind) {
    case K_PCT:   return (int32_t)((k * 100u) / 127u);
    case K_BIP:   return ((int32_t)v - 64) * 10;
    case K_CENTS: return ((int32_t)v - (int32_t)ctx) * 10;
    case K_OCT:   return (int32_t)v - (int32_t)ctx;
    case K_HZ:    return (int32_t)fm1_note_mhz((int32_t)k
                                               + FM1_TPT_CUT_OFFSET);
    /* A SETTLE, or a HOLD. The settle table is milliseconds; the hold is
     * FM1_ENV_ONE / a, one time constant, which is what fm1_env_set_hold_q8
     * counts with -- printing it from the settle table made the knob lie by
     * a factor of 4.6. Position 0 holds for nothing at all, which is the
     * same `q8 >= 256` the setter tests. */
    case K_MS:    return ctx
                      ? (int32_t)(k ? fm1_samples_um((uint32_t)FM1_ENV_ONE
                                                     / fm1_env_a[k])
                                    : 0u)
                      : (int32_t)((uint32_t)fm1_env_ms[k] * 1000u);
    case K_RATE:  return (int32_t)fm1_lfo_mhz[k];
    case K_SRATE: return (int32_t)fm1_crush_hz[k];
    /* The same expression fm1_crush_step() turns into the quantiser step,
     * rather than a second copy of the arithmetic that could drift. */
    case K_BITS:  return (int32_t)(2u + (k * 14u) / 127u);
    case K_DMS:   return (int32_t)fm1_samples_um(fm1_fx_delay_tab[k]);
    case K_RVMS:  return (int32_t)FM1_RV_PRE_MS(k);
    case K_CURVE: return fm1_env_curve_signed(v);
    case K_RVSEC: return (int32_t)fm1_rv_rt60_cs(ctx, (uint8_t)k);
    case K_SLEW:  return (int32_t)FM1_LFO_SLEW_MPCT(k);
    default:      return 0;
    }
}

/* THE VALUE AT A Q8 KNOB POSITION -- the byte plus the fine layer.
 *
 * ONE interpolator for all fifteen, which is what makes the rule statable on
 * the wire: between two published entries the reading moves linearly, and a
 * host that does the same gets the device's number rather than one of its
 * own. It used to be five separate functions interpolating five different
 * quantities in five different units, which is exactly how a host ends up
 * unable to reproduce any of them.
 *
 * A kind without FM1_QF_INTERP has no fine layer behind it, so `q8 & 255` is
 * always zero there and the branch costs nothing.
 *
 * `max` is the control's own, because two kinds do not run to 127 -- DETUNE
 * stops at 100 counts of a cent and OCTAVE at 8. Past either end the reading
 * HOLDS rather than wrapping. */
static inline int32_t fm1_quant_q8(uint8_t kind, uint8_t ctx, uint8_t max,
                                   int32_t q8)
{
    int32_t i = q8 >> 8, f = q8 & 255, a, b;

    if (i < 0)                { i = 0;            f = 0; }
    if (i >= (int32_t)max)    { i = (int32_t)max; f = 0; }
    a = fm1_quant_at(kind, ctx, (uint8_t)i);
    if (!f) return a;
    b = fm1_quant_at(kind, ctx, (uint8_t)(i + 1));
    /* 64-bit MULTIPLY, which the chip has; the shift is not a divide. The
     * widest step is K_HZ's top octave, 1.1 MHz of milli-hertz by 255, which
     * would still fit 32 bits -- the cast is here so that the next table to
     * grow does not have to re-derive that. */
    return a + (int32_t)(((int64_t)(b - a) * (int64_t)f) >> 8);
}

/* HOW MANY BYTES A VALUE NEEDS ON THE WIRE, 1 to 4.
 *
 * SCANNED, not declared. A hand-written width beside a generated table is
 * recurring bug family 12 wearing a different hat -- the table grows, the
 * width does not, and every value past the field truncates silently into a
 * plausible wrong number. This reads the real values and answers from them,
 * so a regenerated sweep widens the field by itself.
 *
 * `~v` and not `-v` for a negative: two's complement reaches one further
 * down than up, so -128 needs the same byte 127 does. */
static inline uint8_t fm1_quant_width(uint8_t kind, uint8_t ctx, uint8_t max)
{
    fm1_quant_t q;
    uint32_t i, need = 0u, m;
    int32_t v;

    if (!fm1_quant_of(kind, &q)) return 0u;
    for (i = 0u; i <= (uint32_t)max; i++) {
        v = fm1_quant_at(kind, ctx, (uint8_t)i);
        m = (uint32_t)(v < 0 ? ~v : v);
        if (m > need) need = m;
    }
    if (q.flags & FM1_QF_SIGNED)
        return need < 128u ? 1u : need < 32768u ? 2u
             : need < 8388608u ? 3u : 4u;
    return need < 256u ? 1u : need < 65536u ? 2u
         : need < 16777216u ? 3u : 4u;
}

#endif /* FM1_QUANT_H */
