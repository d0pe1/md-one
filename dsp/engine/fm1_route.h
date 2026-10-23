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
    FX_NTYPES
};

static const char *const FM1_FXNAME[FX_NTYPES] = {
    "OFF", "CHORUS", "FOLD", "WIDTH", "LOWPASS", "HIGHPASS", "CRUSH"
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
    "----", "RATE", "DRIVE", "WIDTH", "CUTOFF", "CUTOFF", "RATE"
};
static const char *const FM1_FX_P2[FX_NTYPES] = {
    "----", "DEPTH", "BIAS", "----", "RES", "RES", "BITS"
};
static const uint8_t FM1_FX_P1_KIND[FX_NTYPES] = {
    K_NUM, K_NUM, K_NUM, K_BIP, K_HZ, K_HZ, K_SRATE
};
static const uint8_t FM1_FX_P2_KIND[FX_NTYPES] = {
    K_NUM, K_NUM, K_BIP, K_NUM, K_NUM, K_NUM, K_BITS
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

#define FM1_FX_CHANS   4
#define FM1_MIX_CHANS  4

/* Asked by predicate, never by arithmetic on the enum.
 *
 * The rack used to test `d >= DEST_FX1 && d < DEST_OUT` to mean "an effect
 * channel", which was true only while the effects were the last thing before
 * OUT. Adding the mix buses between them would have made that test quietly
 * include a bus and index fx[] past its end. */
#define DEST_IS_FX(d)   ((d) >= DEST_FX1  && (d) < DEST_FX1  + FM1_FX_CHANS)
#define DEST_IS_MIX(d)  ((d) >= DEST_MIX1 && (d) < DEST_MIX1 + FM1_MIX_CHANS)
#define DEST_FX_IDX(d)  ((uint32_t)((d) - DEST_FX1))
#define DEST_MIX_IDX(d) ((uint32_t)((d) - DEST_MIX1))

#endif /* FM1_ROUTE_H */
