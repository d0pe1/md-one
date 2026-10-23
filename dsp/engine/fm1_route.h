/* SPDX-License-Identifier: MIT
 *
 * What effects exist, and where a signal can go.
 *
 * Split out of fm1_rack.h for the same reason fm1_fmode.h was split out of
 * fm1_filter.h: that header embeds braids::Svf and is therefore C++ only,
 * while the firmware's UI is C and has to put an effect name and a
 * destination on the screen. These are parameter VALUES, so they belong
 * beside the P_* and G_* indices in fm1_params.h, which are also plain C.
 *
 * fm1_rack.h includes this, so nothing that used the enums had to change.
 */
#ifndef FM1_ROUTE_H
#define FM1_ROUTE_H

/* For the K_* display kinds. fm1_params.h includes nothing but <stdint.h>
 * and writes its own maxima as literals precisely so it does not depend on
 * this header, so the edge only runs one way and there is no cycle. */
#include "fm1_params.h"
/* K_SRATE promises a number in hertz, and this is where that number comes
 * from. Carried here rather than left to each caller so that declaring the
 * kind and being able to print it are the same include -- fm1_lfo.h does the
 * same with fm1_lfo_table.h for K_RATE. */
#include "../shared/fm1_crush_table.h"

/* New types go on the END of this list. The byte is stored in a patch and
 * mirrored as a literal in fm1_drone_c.h; inserting in the middle renumbers
 * every effect after it and silently reinterprets saved patches. */
enum {
    FX_NONE = 0,
    FX_CHORUS,      /* modulated short delay, stereo by construction */
    FX_FOLD,        /* wavefolder: drive, then reflect */
    FX_WIDTH,       /* mid/side width */
    FX_LP,          /* state-variable low pass, stereo */
    FX_HP,
    FX_CRUSH,       /* sample-and-hold downsampler plus a bit mask */
    FX_DELAY,       /* ping-pong, one mono line, damped feedback */
    /* Three rooms, one topology. They are separate TYPES rather than one
     * reverb with a mode byte because ALGORITHM on the EFFECT page already
     * selects the type -- so "another algorithm" IS another entry here,
     * and LOWPASS and HIGHPASS set the precedent for two names over one
     * implementation. */
    FX_VERB,        /* Griesinger plate, Clouds' lengths: the big one */
    FX_PLATE,       /* the same, two thirds the size and more diffused */
    FX_SHIMR,       /* plate plus an octave-up pitch shifter in the loop */
    FX_NTYPES
};

static const char *const FM1_FXNAME[FX_NTYPES] = {
    "OFF", "CHORUS", "FOLD", "WIDTH", "LOWPASS", "HIGHPASS", "CRUSH",
    "DELAY", "HALL", "PLATE", "SHIMMER"
};

/* What P1 and P2 mean per effect, and how each is SHOWN.
 *
 * Same argument as the slots: "FX1 P1" on a screen is a knob nobody trusts.
 * WIDTH's P1 is centred -- 64 is the image unchanged, below it narrows
 * toward mono and above it widens -- and FOLD's P2 pushes the fold either
 * side of zero. Both read as "half" rather than "none" on a plain scale.
 *
 * These were two uint8 "is it bipolar" flags. They carry the whole K_* kind
 * now, because bipolarity was not the only thing the screen was getting
 * wrong: an effect channel's CUTOFF is a MIDI note -- fx_chan_set_p1_q8
 * hands it to fm1_tpt_set_pitch exactly as the voice filter does -- and the
 * voice filter has printed it in hertz since K_HZ existed while the rack
 * printed the raw byte. One table, one answer. */
static const char *const FM1_FX_P1[FX_NTYPES] = {
    "----", "RATE", "DRIVE", "WIDTH", "CUTOFF", "CUTOFF", "RATE", "TIME",
    "DECAY", "DECAY", "DECAY"
};
/* SHIMMER spends its second knob on the octave rather than on damping.
 * Decay and the amount of shimmer are the two things that control what it
 * sounds like; its damping is fixed slightly dark, because an octave-up
 * feedback path that is not damped at all accumulates in the top and turns
 * to glass. */
static const char *const FM1_FX_P2[FX_NTYPES] = {
    "----", "DEPTH", "BIAS", "----", "RES", "RES", "BITS", "FEEDBK",
    "DAMP", "DAMP", "SHIMMR"
};
static const uint8_t FM1_FX_P1_KIND[FX_NTYPES] = {
    K_NUM, K_NUM, K_NUM, K_BIP, K_HZ, K_HZ, K_SRATE, K_DMS,
    K_PCT, K_PCT, K_PCT
};
static const uint8_t FM1_FX_P2_KIND[FX_NTYPES] = {
    K_NUM, K_NUM, K_BIP, K_NUM, K_NUM, K_NUM, K_BITS, K_PCT,
    K_PCT, K_PCT, K_PCT
};

/* Where a node's output goes. One value, one cable. Shared by voices and
 * effect channels -- a voice routes exactly the way an effect does, which is
 * what makes the mental model one thing instead of two.
 *
 * CH1..4 are the MIXER CHANNELS: each sums whatever points at it, applies a
 * level and a pan, and lands in the SUM. The sum is the last stage and goes
 * to the output; nothing routes out of it.
 *
 *     voices / FX  ->  CH1..4  ->  SUM  ->  OUT
 *
 * A channel has no destination of its own, deliberately -- one that could be
 * routed into an effect would make the graph cyclic in a way nothing else
 * here is, and the case it would serve (submix, then reverb) is already
 * reachable by pointing those voices at the same effect channel.
 *
 * OUT is the sum reached directly, for a voice that wants no channel strip
 * between it and the output. */
enum {
    DEST_OFF = 0,   /* unplugged: this node is not heard, nor is anything
                     * whose only path to the output runs through it */
    DEST_FX1, DEST_FX2, DEST_FX3, DEST_FX4,
    DEST_MIX1, DEST_MIX2, DEST_MIX3, DEST_MIX4,
    DEST_OUT,
    DEST_NDEST
};

static const char *const FM1_DESTNAME[DEST_NDEST] = {
    "---", "FX1", "FX2", "FX3", "FX4",
    "CH1", "CH2", "CH3", "CH4", "SUM"
};

/* FM1_FX_CHANS / FM1_MIX_CHANS moved UP into fm1_params.h (which this file
 * already includes). The modulation target map needs them to size its FX and
 * MIX runs, and fm1_params.h cannot include this file back without a cycle.
 * They are still the same two numbers in one place. */

/* --- the per-channel sample line -------------------------------------------
 *
 * One buffer per effect channel, shared by every effect that needs memory.
 * The chorus had its own 8 KiB of int32 and nothing else had any, which is
 * why there was no delay and no reverb; this is that buffer grown to the
 * size the pool can afford and handed to whichever effect is loaded.
 *
 * The size is an arithmetic result, not a preference. .pool is 336 KiB and
 * the engine already used 191 KiB of it, so with four channels:
 *
 *     16384 int16 = 32 KiB a channel = 128 KiB,  48 KiB of pool left over
 *     20480 int16 = 40 KiB a channel = 160 KiB,  21 KiB left over
 *
 * The second buys 93 ms more delay and spends more than half the remaining
 * headroom to get it. If that trade is ever worth making, this is the only
 * number that has to change.
 *
 * int16, which the chorus deliberately was not -- "this sits on a bus
 * carrying up to 4.0, so an int16 line would clip on every loud patch".
 * That stays true of a RAW int16 line and is why fx_line_pack exists: the
 * bus is scaled by four on the way in, so the line reaches 4.0 and only
 * soft-clips above it, at the cost of two bits of resolution. A 1.0 signal
 * keeps 13 bits, about 78 dB, which is below anything a delay tail or a
 * chorus's wet path can show. Four bytes a sample would have bought those
 * two bits back for half the delay time, which is the worse trade.
 *
 * The geometry lives here rather than in fm1_rack.h because the UI has to
 * turn the TIME knob into milliseconds and fm1_rack.h is C++ only.
 */
#define FM1_FX_LINE   16384u                    /* int16 samples per channel */
#define FM1_FX_LMASK  (FM1_FX_LINE - 1u)

/* The chorus's tap window, a small region at the bottom of the line. It
 * needs 20 ms, not 371, and it needs two of them -- so the right side
 * lives at the midpoint and the two never meet. */
#define FM1_FX_CWIN   1024u                     /* 23 ms at 44.1 kHz */
#define FM1_FX_CMASK  (FM1_FX_CWIN - 1u)
#define FM1_FX_CSIDE  (FM1_FX_LINE / 2u)        /* where the right side starts */

/* DELAY time, in samples. Linear in TIME rather than exponential, unlike
 * every other rate in the instrument: an LFO is set by feel and a delay is
 * set against a tempo, so even steps of 2.9 ms are what the knob wants.
 * Two samples short of the line so the interpolator's second tap cannot
 * reach past the write pointer. */
#define FM1_FX_DMIN   441                       /* 10.0 ms */
#define FM1_FX_DMAX   ((int32_t)FM1_FX_LINE - 2)/* 371.4 ms */

/* Q8 samples for a Q8 knob position. The multiply peaks at 15941 * 32512,
 * which is 518 million -- inside int32 with a factor of four to spare. */
static inline int32_t fm1_fx_delay_q8(int32_t q8)
{
    if (q8 < 0) q8 = 0;
    if (q8 > 127 << 8) q8 = 127 << 8;
    return (FM1_FX_DMIN << 8) + ((FM1_FX_DMAX - FM1_FX_DMIN) * q8) / 127;
}

/* Asked by predicate, never by arithmetic on the enum.
 *
 * The rack used to test `d >= DEST_FX1 && d < DEST_OUT` to mean "an effect
 * channel", which was true only while the effects were the last thing before
 * OUT. Adding the mix buses between them would have made that test quietly
 * include a bus and index fx[] past its end. */
/* The three rooms share one implementation, so the rack asks by predicate
 * rather than listing them -- the same discipline DEST_IS_FX follows below,
 * and for the same reason: a test written as `t >= FX_VERB` would silently
 * swallow whatever gets appended next. */
#define FX_IS_VERB(t)   ((t) == FX_VERB || (t) == FX_PLATE || (t) == FX_SHIMR)

#define DEST_IS_FX(d)   ((d) >= DEST_FX1  && (d) < DEST_FX1  + FM1_FX_CHANS)
#define DEST_IS_MIX(d)  ((d) >= DEST_MIX1 && (d) < DEST_MIX1 + FM1_MIX_CHANS)
#define DEST_FX_IDX(d)  ((uint32_t)((d) - DEST_FX1))
#define DEST_MIX_IDX(d) ((uint32_t)((d) - DEST_MIX1))

#endif /* FM1_ROUTE_H */
