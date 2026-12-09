/* SPDX-License-Identifier: MIT
 *
 * THE PARAMETER ADDRESS: (block, instance, control).
 *
 * This exists so a host can name a control without knowing where it sits.
 * docs/dsp/HOST_CONTROL.md section 4 makes the argument; the short of it is
 * that the flat index into FM1_PDEF / FM1_GDEF is not an address, it is a
 * DERIVED value -- `base + instance * stride + control` -- and the base and
 * the stride are the two things this project changes most often.
 * `G_FX_STRIDE` has gone 12 -> 14 -> 17 -> 25 in recorded history, and each
 * of those renumbered the LFOs, the envelopes, the mix buses and the whole
 * modulation matrix. A plugin that stored flat indices had its automation
 * silently re-pointed four times.
 *
 * `(FX, 0, P1)` meant the same control before and after all three stride
 * changes. That is the whole claim, and it is what a VST3 parameter ID needs
 * to be: stable across versions, because a project file saved against one
 * build is opened against the next.
 *
 * WHAT MAKES THE TRIPLE STABLE, mechanically:
 *
 *   - The block ids below are a DECLARED ENUM, appended to and never
 *     renumbered. They are not indices into anything.
 *   - A control index is a position within its block, and the blocks are
 *     written in terms of the P_* / G_* enum SYMBOLS and the *_STRIDE
 *     macros. A renumbering of the tables moves no control index.
 *   - The two blocks whose members are scattered through their table --
 *     VOICE and GLOBAL -- carry an explicit map, again of symbols. Appending
 *     a parameter means appending to the map; the existing indices do not
 *     move.
 *   - The coverage assertions at the bottom are the teeth. They say that the
 *     blocks TILE their tables exactly: no gap, no overlap, nothing left
 *     over. Add a parameter anywhere, or change any stride, without updating
 *     the block table, and the firmware stops compiling.
 *
 * dsp/tests/test_blocks.cc proves the stronger statement the asserts cannot
 * reach in a constant expression: that the triple -> flat mapping is a
 * BIJECTION onto all 498 parameters.
 *
 * Only fm1_params.h is needed. The band and LFO counts are taken from the
 * enum symbols rather than from fm1_eq.h and fm1_lfo.h so this header stays
 * cheap to include from the firmware's one translation unit; the test checks
 * the two against the real constants.
 */
#ifndef FM1_BLOCKS_H
#define FM1_BLOCKS_H

#include "fm1_params.h"

/* The counts the strided blocks are built from, where fm1_params.h does not
 * already declare them. Derived from the FIRST CONTROL OF THE LAST INSTANCE,
 * which is an enum symbol and so survives a renumbering -- not from an
 * adjacency to whatever happens to follow the block. */
#define FM1_EQ_NBAND ((P_EQ3_MODE  - P_EQ_BASE)  / P_EQ_STRIDE  + 1)
#define FM1_NLFO     ((G_LFO4_RATE - G_LFO_BASE) / G_LFO_STRIDE + 1)

/* THE BLOCK IDS. Part of the wire protocol: appended to, never renumbered,
 * never reordered. firmware/firmware/src/bridge.c sends these bytes and a
 * host stores them in a project file.
 *
 * Ten blocks tile all 498 parameters. The four voice blocks are indexed by a
 * voice-major instance (`instance = voice * per + sub`); the six global ones
 * are indexed directly.
 *
 * VOICE and GLOBAL are the two "everything else" blocks: the voice controls
 * that are not in the EQ, the output cables or the insert slots, and the
 * four globals that are not in a strided block (MASTER, SPREAD, HAAS and the
 * appended OUT GAIN). They have no base or stride; they have a map. */
enum {
    FM1_B_VOICE = 0,
    FM1_B_EQ,
    FM1_B_OUT,
    FM1_B_SL,
    FM1_B_GLOBAL,
    FM1_B_FX,
    FM1_B_LFO,
    FM1_B_EN,
    FM1_B_MIX,
    FM1_B_MD,
    FM1_NBLOCK
};

/* `instance` walks the per-voice table: voice = instance / per. */
#define FM1_BF_VOICE  0x01u

typedef struct {
    const char *name;   /* the instrument's own prefix, not a new vocabulary */
    uint8_t flags;
    uint8_t per;        /* instances per voice; 0 on a global block */
    uint8_t ninst;
    uint8_t nctl;
} fm1_block_t;

/* THE VOICE BLOCK'S MEMBERS, in control order.
 *
 * Written as symbols, so inserting a parameter into the P_* enum renumbers
 * the flat table and moves NOTHING here. A new voice parameter is APPENDED
 * to this list and takes the next control index; every index already issued
 * keeps its meaning, which is the entire point.
 *
 * What is NOT here is what belongs to the EQ, the output cables and the
 * insert slots -- those are blocks of their own, so each parameter has
 * exactly one address. */
static const uint8_t FM1_VOICE_MAP[] = {
    P_SHAPE, P_TIMBRE, P_COLOR, P_FM, P_MOD, P_DRIFT_RATE,
    P_OCTAVE, P_DETUNE, P_GLIDE,
    P_F1_TYPE, P_F1_CUT, P_F1_RES, P_F1_MIX,
    P_F2_TYPE, P_F2_CUT, P_F2_RES, P_F2_MIX,
    P_DRIVE,
    P_ATTACK, P_HOLD, P_DECAY, P_SUSTAIN, P_RELEASE,
    P_LEVEL, P_PAN, P_MONO,
    P_F1_POLE, P_F2_POLE,
    P_ENV_MODE, P_ENV_ACRV, P_ENV_RCRV,
    /* STRUCT, the Plaits string's third macro control. Appended, so every
     * control index already issued keeps its meaning -- which is what the
     * note at the top of this list is for. */
    P_STRUCT,
    /* GLIDE's shape. Appended beside STRUCT and not beside GLIDE, which is
     * the same discipline: the list's ORDER is the control index a host has
     * already been told, so a new parameter goes on the end wherever it
     * belongs by subject. */
    P_GLIDE_CRV
};
#define FM1_VOICE_NCTL ((int)(sizeof FM1_VOICE_MAP))

/* The globals that are not in a strided block. G_GAIN is last in the table
 * and third here: the enum's order is a history of what was appended when,
 * and a control index does not have to repeat it. */
static const uint16_t FM1_GLOBAL_MAP[] = {
    G_MASTER, G_SPREAD, G_HAAS, G_GAIN,
    /* THE CHANNEL MAP AND THE VOICE MODE. Singletons with no stride of their
     * own, which is precisely what this block is for -- so they need no new
     * block id, and a host reaches them the moment the walk reports them.
     *
     * Appended rather than placed by subject, for the reason the comment
     * above already gives: a control index issued once is in somebody's
     * project file, and tidiness is not worth renumbering GAIN. */
    G_V1_CH, G_V2_CH, G_V3_CH, G_VOICE_MODE,
    /* THE FOUR MACRO KNOBS. Singletons with no stride, which is exactly
     * what this block is for, so they need no block id of their own and a
     * host reaches them the moment the descriptor walk reports them.
     *
     * That matters more here than for most parameters: a macro is useless
     * to a host it cannot see, and the whole point of one is that something
     * outside the instrument -- a fader bank, an automation lane -- drives
     * it. */
    G_MACRO1, G_MACRO2, G_MACRO3, G_MACRO4,
    /* THE NOTE MODES AND THE NOTE PRIORITY. Singletons again, appended
     * again, and they land next to the channel map in the only place that
     * matters to a player -- the MIDI page's second bank -- without having
     * to sit next to it here. */
    G_V1_NOTE, G_V2_NOTE, G_V3_NOTE, G_NOTE_PRIO
};
#define FM1_GLOBAL_NCTL \
    ((int)(sizeof FM1_GLOBAL_MAP / sizeof FM1_GLOBAL_MAP[0]))

static const fm1_block_t FM1_BLOCK[FM1_NBLOCK] = {
    [FM1_B_VOICE]  = {"VOICE",  FM1_BF_VOICE, 1,
                      FM1_MD_VOICES,                     FM1_VOICE_NCTL},
    [FM1_B_EQ]     = {"EQ",     FM1_BF_VOICE, FM1_EQ_NBAND,
                      FM1_MD_VOICES * FM1_EQ_NBAND,      P_EQ_STRIDE},
    [FM1_B_OUT]    = {"OUT",    FM1_BF_VOICE, FM1_NODE_OUTS,
                      FM1_MD_VOICES * FM1_NODE_OUTS,     P_OUT_STRIDE},
    [FM1_B_SL]     = {"SL",     FM1_BF_VOICE, FM1_SLOTS,
                      FM1_MD_VOICES * FM1_SLOTS,         P_SL_STRIDE},
    [FM1_B_GLOBAL] = {"GLOBAL", 0, 0, 1,                 FM1_GLOBAL_NCTL},
    [FM1_B_FX]     = {"FX",     0, 0, FM1_FX_CHANS,      G_FX_STRIDE},
    [FM1_B_LFO]    = {"LFO",    0, 0, FM1_NLFO,          G_LFO_STRIDE},
    [FM1_B_EN]     = {"EN",     0, 0, FM1_MOD_ENVS,      G_EN_STRIDE},
    [FM1_B_MIX]    = {"MIX",    0, 0, FM1_MIX_CHANS,     G_MIX_STRIDE},
    [FM1_B_MD]     = {"MD",     0, 0, FM1_MD_SLOTS,      G_MD_STRIDE},
};

#define FM1_BLOCK_IS_VOICE(b) ((FM1_BLOCK[b].flags & FM1_BF_VOICE) != 0u)

/* A TRIPLE -> a voice and a flat index. 0 if the triple names nothing.
 *
 * The one place the derived value is computed, and the only place it is
 * allowed to be. Everything above the bridge speaks in triples; everything
 * below it speaks in flat indices; this is the seam, and the asserts at the
 * bottom of the file are what keep the seam honest.
 *
 * `*voice` is meaningless and set to 0 for a global block; the caller knows
 * which it asked for from FM1_BLOCK_IS_VOICE. */
static inline int fm1_block_addr(uint8_t blk, uint8_t inst, uint8_t ctl,
                                 uint8_t *voice, uint16_t *idx)
{
    const fm1_block_t *b;
    uint8_t sub;

    if (blk >= (uint8_t)FM1_NBLOCK) return 0;
    b = &FM1_BLOCK[blk];
    if (inst >= b->ninst || ctl >= b->nctl) return 0;

    if (b->flags & FM1_BF_VOICE) {
        *voice = (uint8_t)(inst / b->per);
        sub    = (uint8_t)(inst % b->per);
    } else {
        *voice = 0;
        sub    = inst;
    }

    switch (blk) {
    case FM1_B_VOICE:  *idx = FM1_VOICE_MAP[ctl];           return 1;
    case FM1_B_EQ:     *idx = (uint16_t)P_EQ(sub, ctl);     return 1;
    case FM1_B_OUT:    *idx = (uint16_t)P_OUT(sub, ctl);    return 1;
    case FM1_B_SL:     *idx = (uint16_t)P_SL(sub, ctl);     return 1;
    case FM1_B_GLOBAL: *idx = FM1_GLOBAL_MAP[ctl];          return 1;
    case FM1_B_FX:     *idx = (uint16_t)G_FX(sub, ctl);     return 1;
    case FM1_B_LFO:    *idx = (uint16_t)G_LFO(sub, ctl);    return 1;
    case FM1_B_EN:     *idx = (uint16_t)G_EN(sub, ctl);     return 1;
    case FM1_B_MIX:    *idx = (uint16_t)G_MIX(sub, ctl);    return 1;
    case FM1_B_MD:     *idx = (uint16_t)G_MD(sub, ctl);     return 1;
    default:           return 0;
    }
}

/* --- THE TEETH ------------------------------------------------------------
 *
 * The blocks must TILE their tables. These are the assertions the exercise
 * is for: a base or a stride that moves without the block table moving with
 * it is a compile error here, in this file, rather than a plugin whose
 * automation lanes quietly point at the wrong knob.
 *
 * They catch the two things that actually happen:
 *
 *   A STRIDE GROWS. `G_LFO_STRIDE` 8 -> 9 adds four parameters to the
 *   global table, NGPARAM goes 308 -> 312, and the sum below follows it --
 *   because FM1_BLOCK[FM1_B_LFO].nctl IS G_LFO_STRIDE. That one is meant to
 *   pass once the stride itself moves: the LFO block simply has one more
 *   control and every control index already issued still means what it
 *   meant. It is NOT meant to pass before that, and it did not -- adding
 *   G_LFO1_SLEW..G_LFO4_SLEW to the enum with the stride still at 8 fired
 *   this exact assertion ("size '-1' of array
 *   'fm1_global_blocks_tile_the_global_table' is negative"), which is the
 *   file doing the only job it has. What it proves is that nothing
 *   ELSE silently absorbed the change.
 *
 *   A PARAMETER IS APPENDED. A new global singleton, or a new voice control,
 *   changes NGPARAM or NPARAM and nothing else. The sum no longer matches
 *   and the build stops until the parameter is given an address -- which is
 *   exactly the moment to decide what its control index is, rather than
 *   discovering months later that it was never reachable.
 *
 * A C89-compatible static assert: a negative array bound is a diagnostic in
 * every compiler this tree uses, and fm1_params.h already carries three of
 * them. */
typedef char fm1_voice_blocks_tile_the_voice_table[
    FM1_VOICE_NCTL
    + FM1_EQ_NBAND  * P_EQ_STRIDE
    + FM1_NODE_OUTS * P_OUT_STRIDE
    + FM1_SLOTS     * P_SL_STRIDE == NPARAM ? 1 : -1];

typedef char fm1_global_blocks_tile_the_global_table[
    FM1_GLOBAL_NCTL
    + FM1_FX_CHANS  * G_FX_STRIDE
    + FM1_NLFO      * G_LFO_STRIDE
    + FM1_MOD_ENVS  * G_EN_STRIDE
    + FM1_MIX_CHANS * G_MIX_STRIDE
    + FM1_MD_SLOTS  * G_MD_STRIDE == NGPARAM ? 1 : -1];

/* The FX channel's stride is its routing plus its sixteen slots, and three
 * separate things read `ctl - G_FX_P1` as a slot number. If the stride and
 * the slot count ever disagree the descriptor names a slot that is not
 * there. */
typedef char fm1_fx_stride_holds_its_slots[
    G_FX_P1 + FM1_FX_NPARM == G_FX_STRIDE ? 1 : -1];

/* An instance or a control number is one byte on the wire. */
typedef char fm1_block_instances_fit_a_byte[
    FM1_MD_SLOTS <= 255 && FM1_MD_VOICES * FM1_NODE_OUTS <= 255 ? 1 : -1];
typedef char fm1_block_controls_fit_a_byte[
    FM1_VOICE_NCTL <= 255 && G_FX_STRIDE <= 255 ? 1 : -1];

#endif /* FM1_BLOCKS_H */
