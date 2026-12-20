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
/* FP_* and FM1_FPOLE_NAME: the rack's filters take a slope now, and
 * they take the SAME one the voice filters do rather than inventing a
 * second list. */
#include "fm1_fpole.h"
#include "../shared/fm1_crush_table.h"
#include "../shared/fm1_delay_table.h"

/* New types go on the END of this list. The byte is stored in a patch and
 * mirrored as a literal in fm1_drone_c.h; inserting in the middle renumbers
 * every effect after it and silently reinterprets saved patches. */
enum {
    FX_NONE = 0,
    FX_CHORUS,      /* modulated short delay, stereo by construction */
    FX_FOLD,        /* wavefolder: drive, then reflect */
    /* OVERDRIVE. The odd-symmetric cubic the mixer's DRIVE and the insert
     * slots already use -- third and fifth harmonic, no second and no DC
     * -- so a rack channel can saturate without being a wavefolder.
     *
     * They are not the same effect and that is the point: a clipper
     * REMOVES harmonics as it compresses the peaks, a folder ADDS them by
     * reflecting. One is warmth and the other is destruction. */
    FX_DRIVE,
    FX_WIDTH,       /* mid/side width */
    FX_LP,          /* state-variable low pass, stereo */
    FX_HP,
    FX_CRUSH,       /* sample-and-hold downsampler plus a bit mask */
    FX_DELAY,       /* ping-pong, one mono line, damped feedback */
    /* ONE REVERB. Griesinger plate; the room is a PARAMETER (RV_ROOM
     * below), not three types.
     *
     * It was three -- HALL, PLATE and SHIMMER -- on the argument that
     * ALGORITHM already selects the type so another algorithm IS another
     * entry here. That was wrong for a reason the type list could not
     * show: they share one delay line and FM1_RV_MAX caps how many may
     * load, so they can NEVER coexist. Three mutually exclusive entries
     * pretending to be three choices. */
    FX_VERB,
    FX_NTYPES
};

static const char *const FM1_FXNAME[FX_NTYPES] = {
    "OFF", "CHORUS", "FOLD", "DRIVE", "WIDTH", "LOWPASS", "HIGHPASS",
    "CRUSH", "DELAY", "REVERB"
};

/* The reverb's rooms, on its ROOM parameter. HALL and PLATE are two
 * geometries; SHIMMER is the plate with the octave-up shifter crossfaded
 * into one loop tap. */
/* Smallest to largest, so the knob reads as a size -- and SHIMMER last,
 * because it is a character rather than a space: the plate with an
 * octave-up shifter crossfaded into one loop tap.
 *
 * The default knob (64) lands on HALL, which is what the reverb has always
 * opened as. */
enum { RV_ROOM = 0, RV_PLATE, RV_HALL, RV_SHIMMER, RV_NROOM };
static const char *const FM1_RVROOM_NAME[RV_NROOM] = {
    "ROOM", "PLATE", "HALL", "SHIMMER"
};
/* The reverb's PREDELAY / ATTACK in MILLISECONDS, from the same expression
 * the engine bounds them with -- the network runs at HALF RATE, so a line
 * sample is two input samples and a figure derived any other way would be
 * out by exactly a factor of two. */
#define FM1_RV_PRE_MS(v)  (((uint32_t)(v) * ((8192u / 2u - 8u) * 2000u / 44100u)) / 127u)

/* --- DECAY, IN SECONDS ----------------------------------------------------
 *
 * THE KNOB HAS TO CLAIM A TIME. REVERB.md T4 cannot be run against a control
 * that publishes nothing, and "63%" is not a number anyone can check: it is
 * the knob repeating its own position back. This is the published table that
 * test asks for -- knob position to RT60, per room, in CENTISECONDS.
 *
 * MEASURED, NOT DERIVED, and that distinction is the whole of §5 gap 6.
 * The arithmetic there is right as far as it goes: the tank is a figure of
 * eight so the round trip multiplies by krt twice, HALL's round trip is
 * 7,657 half-rate samples (827+1019+1709 through one half, 953+829+2320 --
 * del2's TAP, not its length -- through the other) = 347 ms at 22.05 kHz,
 * and at krt = 0.98 that is 0.351 dB a lap and RT60 = 59.3 s. Every step of
 * that is sound and HALL measures 45.5 s, which is 23% under it, not the
 * order of magnitude the gap implies. What was missing was a measurement:
 * envelope() printed twelve means of |L| and never a time, so there was
 * nothing to disagree WITH.
 *
 * WHERE THE REMAINING 23% GOES, and why it is not the same in every room:
 * fx_rv_pack truncates TOWARD ZERO. That is deliberate and right -- a
 * symmetric rounding mode is what stops the loop manufacturing DC -- but it
 * costs up to one LSB of MAGNITUDE on every line write, and there are six
 * of them in a round trip. A fixed loss per lap is a growing FRACTION as the
 * tail falls, so it shortens the tail, and it does so in proportion to laps
 * per second: ROOM recirculates 7.9 times a second against HALL's 2.9 and so
 * pays nearly three times as often. ROOM measures 12.7 s at DECAY 127
 * against the loop gain's 21.7 -- 42% under -- where HALL is 23% under and
 * PLATE 26%. `rt60_level()` in the probe is the proof: the same tail excited
 * 20 dB quieter reads 26.1 s in HALL instead of 45.5, which a decay set by
 * the loop gain alone could not do.
 *
 * SHIMMER is a different story again and is not krt at all above the middle
 * of the knob. Its damping is pinned to FM1_RV_KLPS = 0.90 whatever DAMP
 * says, and the octave shifter sits in the loop tap with its own crossfade
 * loss, so the tail saturates: 1.5 s at DECAY 48 and 2.8 s at 127, against
 * the plate's 36.5 s of loop gain. The table says 2.8 s because that is what
 * it does.
 *
 * SEVENTEEN ANCHORS, every eight knob steps plus the top, interpolated.
 * A full 128 entries per room is 1 KB of ROM to resolve a curve that moves
 * at most 38% between adjacent anchors; linear interpolation across that is
 * under 1.5% of error, which is a tenth of T4's tolerance. 136 bytes.
 *
 * Produced by `make -C dsp verb` -- rt60_cal(), Schroeder backward
 * integration of a 500 ms 220 Hz burst at -6 dBFS, T30 fitted between -5 and
 * -35 dB and doubled. Because the decay is level-dependent (above), the
 * excitation level is part of the specification of this table and not an
 * incidental of the probe.
 */
/* REGENERATED after fx_rv_packe and fx_rv_mule stopped the loop losing an
 * LSB of magnitude at every quantiser (fm1_rack.h). The tails got LONGER --
 * ROOM's top went 12.67 s to 17.81, PLATE's 27.06 to 41.47, HALL's 45.46 to
 * 54.88 -- so these numbers moved with them. Leaving the old ones would
 * have put the display 35% under what the instrument does, where T4 allows
 * 15%. The values are rt60_cal()'s output pasted, nothing else. */
static const uint16_t FM1_RV_RT60CS[RV_NROOM][17] = {
/* ROOM    */ {  56,   60,   65,   71,   82,   95,  111,  137,  174,
                227,  307,  417,  575,  830, 1203, 1620, 1781 },
/* PLATE   */ {  84,  101,  121,  142,  168,  203,  246,  305,  394,
                524,  721,  971, 1391, 1996, 2851, 3773, 4147 },
/* HALL    */ { 110,  132,  165,  197,  241,  291,  359,  445,  567,
                730,  959, 1305, 1831, 2622, 3754, 4992, 5488 },
/* SHIMMER */ {  71,   81,   93,  106,  120,  135,  153,  169,  186,
                203,  222,  240,  256,  270,  281,  289,  291 },
};

/* RT60 in CENTISECONDS for a room and a DECAY knob position.
 *
 * Integer throughout and no 64-bit divide: the firmware compiles this for
 * pi32v2, where both are a link error rather than a slow path. The largest
 * product is 1,238 * 7 -- HALL's 3754 to 4992 is the steepest step in the
 * table. */
static inline uint32_t fm1_rv_rt60_cs(uint8_t room, uint8_t knob)
{
    uint32_t r = room < (uint32_t)RV_NROOM ? (uint32_t)room : 0u;
    uint32_t v = (uint32_t)knob & 127u;
    uint32_t i = v >> 3;                        /* 0..15 */
    uint32_t f = v & 7u;
    uint32_t a = FM1_RV_RT60CS[r][i];
    uint32_t b = FM1_RV_RT60CS[r][i + 1u];
    /* The last anchor sits at knob 127, not at 128, so its span is seven. */
    if (i == 15u) return a + ((b - a) * f + 3u) / 7u;
    return a + ((b - a) * f + 4u) / 8u;
}

static inline uint8_t fm1_fx_room(uint8_t v)
{
    uint32_t n = ((uint32_t)v * (uint32_t)RV_NROOM) / 128u;
    return (uint8_t)(n < (uint32_t)RV_NROOM ? n : (uint32_t)RV_NROOM - 1u);
}

/* WHAT EACH OF THE SIXTEEN SLOTS MEANS, PER EFFECT, and how it is shown.
 *
 * Four rows of four on one page, all drawn, with a box round the row the
 * knobs are driving. P1 is MIX for every type -- first knob, first row.
 *
 * "----" is a slot the type does not use. Those are inert and greyed, and
 * there are fewer of them than there used to be: a reverb earns a dozen.
 *
 * The screen label comes from here rather than from FM1_GDEF because the
 * meaning is per TYPE, not per parameter -- "FX2 P7" is a knob nobody
 * trusts. Same reason the slots carry their own display kinds: an effect
 * cutoff is a MIDI note and prints in hertz, CRUSH's two are a sample rate
 * and a word length.
 */
#define FXP(a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p)     { a,b,c,d,e,f,g,h,i,j,k,l,m,n,o,p }

static const char *const FM1_FX_PN[FX_NTYPES][FM1_FX_NPARM] = {
/* NONE   */ FXP("MIX","----","----","----","----","----","----","----",
                 "----","----","----","----","----","----","----","----"),
/* CHORUS */ FXP("MIX","RATE","DEPTH","----","----","----","----","----",
                 "----","----","----","----","----","----","----","----"),
/* FOLD   */ FXP("MIX","DRIVE","BIAS","----","----","----","----","----",
                 "----","----","----","----","----","----","----","----"),
/* DRIVE  */ FXP("MIX","DRIVE","BIAS","----","----","----","----","----",
                 "----","----","----","----","----","----","----","----"),
/* WIDTH  */ FXP("MIX","WIDTH","----","----","----","----","----","----",
                 "----","----","----","----","----","----","----","----"),
/* LP     */ FXP("MIX","CUTOFF","RES","SLOPE","----","----","----","----",
                 "----","----","----","----","----","----","----","----"),
/* HP     */ FXP("MIX","CUTOFF","RES","SLOPE","----","----","----","----",
                 "----","----","----","----","----","----","----","----"),
/* CRUSH  */ FXP("MIX","RATE","BITS","----","----","----","----","----",
                 "----","----","----","----","----","----","----","----"),
/* DELAY  */ FXP("MIX","TIME","FEEDBK","DAMP","SPREAD","SYNC","----","----",
                 "----","----","----","----","----","----","----","----"),
/* REVERB */ FXP("MIX","ROOM","DECAY","DAMP","DIFFUS","SHIMMR","PREDLY","ATTACK",
                 "----","----","----","----","----","----","----","----"),
};

static const uint8_t FM1_FX_PKIND[FX_NTYPES][FM1_FX_NPARM] = {
/* NONE   */ FXP(K_PCT,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
/* CHORUS */ FXP(K_PCT,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
/* FOLD   */ FXP(K_PCT,K_NUM,K_BIP,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
/* DRIVE  */ FXP(K_PCT,K_NUM,K_BIP,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
/* WIDTH  */ FXP(K_PCT,K_BIP,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
/* LP     */ FXP(K_PCT,K_HZ,K_NUM,K_FXPOLE,K_NUM,K_NUM,K_NUM,K_NUM,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
/* HP     */ FXP(K_PCT,K_HZ,K_NUM,K_FXPOLE,K_NUM,K_NUM,K_NUM,K_NUM,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
/* CRUSH  */ FXP(K_PCT,K_SRATE,K_BITS,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
/* DELAY  */ FXP(K_PCT,K_DMS,K_PCT,K_PCT,K_DMODE,K_SYNC,K_NUM,K_NUM,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
/* REVERB */ FXP(K_PCT,K_ROOM,K_RVSEC,K_PCT,K_PCT,K_PCT,K_RVMS,K_RVMS,
                 K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM,K_NUM),
};
#undef FXP

/* MAY THIS SLOT BE SLEWED, ON THIS TYPE?
 *
 * The question fm1_gparam_is_smoothed cannot answer. FM1_GDEF declares every
 * G_FX_P slot K_NUM -- it has to, because one index is ROOM on a reverb,
 * SLOPE on a filter and a plain amount on a wavefolder -- so the smoothing
 * predicate saw a continuous control and walked it. One write of REVERB ROOM
 * 0 -> 127 stepped the geometry three times, re-pointing the line bases and
 * lengths under a sounding tail; LP SLOPE walked the pole count, and
 * changing poles CLEARS the stages the new count does not use.
 *
 * FM1_FX_PKIND above is where a slot's real kind has always lived. This is
 * the one place that reads it for this purpose, so the kind table and the
 * smoothing rule cannot drift apart.
 *
 * An out-of-range type or slot answers "slew": a slot nothing reads cannot
 * click, and the conservative answer for an index that should not exist is
 * the one that changes no behaviour. */
static inline int fm1_fx_slot_is_smoothed(uint8_t type, uint8_t slot)
{
    if (type >= FX_NTYPES || slot >= FM1_FX_NPARM) return 1;
    return fm1_kind_is_smoothed(FM1_FX_PKIND[type][slot]);
}

/* THE SAME QUESTION, WITH THE ONE ANSWER THE KIND TABLE CANNOT GIVE.
 *
 * A synced delay's TIME is not a time. It selects a NOTE VALUE, and K_DMS --
 * a duration -- is exactly the kind you slew. So the table above answers
 * "slew" for the one slot where slewing is worst.
 *
 * fm1_params.h's smoothing rule already states why, and states it about
 * K_SYNC: "landing between 1/8 and 1/8D would be a delay time that is not
 * any subdivision at all, which is the single thing the control is for."
 * That was written when SYNC ITSELF was the subdivision. Moving the
 * subdivision onto TIME moved the hazard and left the guard behind.
 *
 * Measured before this existed: TIME from knob 20 to 110 with SYNC on walked
 * NINE divisions over 198 ms, crossfading at every one.
 *
 * `synced` IS A RESOLVED YES/NO, and that is not fussiness. The two callers
 * hold sync in two different representations: the rack's `d_sync` is the
 * SUBDIVISION (0 means off), while the patch global these knobs are stored
 * in is a raw 0..127 that only means "on" at 64 and above -- fm1_fx_sync_on
 * is the one place that threshold lives. A parameter that silently accepted
 * either would be right for one caller and wrong for the other at every
 * value from 1 to 63. So each caller resolves, and this takes the answer.
 *
 * A parameter rather than a lookup because this header does not own the
 * rack, and because a pure function is the one that can be tested. */
static inline int fm1_fx_slot_is_smoothed_live(uint8_t type, uint8_t slot,
                                               uint8_t synced)
{
    if (type == FX_DELAY && slot == 1u && synced) return 0;
    return fm1_fx_slot_is_smoothed(type, slot);
}

/* AND WHAT THAT SLOT SHOULD BE CALLED A KIND OF, given the same live state.
 *
 * FM1_FX_PKIND is the answer for a slot in isolation. It says K_DMS for a
 * delay's TIME, and that is right: milliseconds are what the knob means the
 * instant the sync switch goes off. But while the channel is following the
 * clock, the same byte SELECTS A NOTE VALUE, and a surface drawing it as a
 * duration would be inventing a number the device does not have -- the
 * screen showed `1/8D` while the plugin beside it showed `186 ms`.
 *
 * K_SYDIV IS A DISPLAY KIND AND NOTHING ELSE. No FM1_GDEF or FM1_FX_PKIND
 * row declares it, nothing stores it, and the byte on the wire is the same
 * 0..127 it has always been. Only the spelling changes, which is why this
 * is a function OVER the table rather than a change to it.
 *
 * Paired with fm1_fx_slot_is_smoothed_live above, and deliberately: the two
 * consequences of a synced TIME -- it must not glide, and it must not read
 * as milliseconds -- are the same fact, and a reader who finds one should
 * fall over the other. `synced` means the same resolved yes/no there. */
static inline uint8_t fm1_fx_slot_display_kind(uint8_t type, uint8_t slot,
                                               uint8_t synced)
{
    if (type >= FX_NTYPES || slot >= FM1_FX_NPARM) return K_NUM;
    if (type == FX_DELAY && slot == 1u && synced) return (uint8_t)K_SYDIV;
    return (uint8_t)FM1_FX_PKIND[type][slot];
}

static inline uint8_t fm1_fx_poles(uint8_t p3)
{
    uint32_t n = ((uint32_t)p3 * (uint32_t)FP_NPOLES) / 128u;
    return (uint8_t)(n < (uint32_t)FP_NPOLES ? n : (uint32_t)FP_NPOLES - 1u);
}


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

/* --- DELAY spread --------------------------------------------------------
 *
 * One mono line, two taps. The LEFT tap is always the delay's TIME; SPREAD
 * chooses where the RIGHT one sits, as a fraction of it. Feedback is taken
 * from the left tap at every spread, so the loop period is TIME throughout
 * and the right tap is a voice inside the repeat rather than a second delay
 * -- which is what makes the whole range fit in one line.
 *
 *     knob   0   1/1    both taps together -- a centred mono echo
 *     knob  43   2/3    a triplet against the left's straight time
 *     knob  64   1/2    right lands between the left's: L . R . L . R
 *     knob 127   1/4    twice inside each repeat: a gallop, not a bounce
 *
 * THIS WAS THREE POSITIONS AND IS NOW A KNOB. The engine never needed the
 * three: fx_delay1 has always read the right tap as a continuous Q8
 * multiple of the left's time, with no branch and no table, and only this
 * setter quantised it -- FM1_DLY_RMUL was {256, 128, 171} for SINGLE,
 * PING-PONG and DUAL. So a sweep costs nothing per sample
 * (docs/dsp/DELAY.md 7.2) and buys the thing that was asked for: the slew
 * between ping and pong.
 *
 * TWO POSITIONS MAY NOT MOVE, and they are the reason this is piecewise and
 * not one straight line. Slot 4 is a byte in every patch ever saved: 0 was
 * SINGLE and 64 -- which is what an UNSET slot holds (fx_chan_init) -- was
 * PING-PONG. So 0 must give exactly 256 and 64 exactly 128 or every patch
 * dialled before this existed moves its stereo image. Two anchors and an
 * end point need two segments:
 *
 *     knob 0..64    256 - 2*v            256 .. 128, exactly 2 a step
 *     knob 65..127  128 - 64*(v-64)/63   127 ..  64, about 1 a step
 *
 * LINEAR IN THE RATIO, not exponential like TIME. TIME is exponential
 * because it spans 150:1 and the ear hears delay times as ratios; this spans
 * 4:1 and is a tap PLACEMENT inside one repeat, where even steps are what a
 * player is reaching for. An exponential sweep over the same four anchors
 * also fails D7: its steps run from 2.8 units at the bottom to 0.7 at the
 * top, so the median step is 1 and the steps down at knob 42 are 2, which
 * reads as a discontinuity to the very test that is there to find one.
 *
 * NO TABLE. docs/dsp/DELAY.md 2.4 specifies "a 128-entry Q8 table"; two
 * lines of arithmetic give the same 128 values exactly, with the anchors
 * visible in the source rather than asserted about 256 bytes of constants.
 * The top is exact as well: (63*64 + 31)/63 = 64, so knob 127 is 64/256 =
 * T/4 and the floor of DELAY.md 6.4 -- the right tap can never collapse
 * onto the write head, and at the shortest TIME it is still 110 samples out.
 *
 * WHAT A STORED 127 BECOMES. It was DUAL, 171/256; it is now 64/256. The
 * old ordering cannot be kept because {256, 128, 171} is not monotone and
 * this knob is. 171 now lands at knob 43, and a patch saved with MODE at the
 * top reads as a gallop rather than a triplet -- the one compatibility break
 * (DELAY.md 2.4), and the reason the patch format's magic wants a bump.
 */
static inline uint16_t fm1_fx_dly_spread(uint8_t v)
{
    if (v > 127u) v = 127u;
    if (v <= 64u) return (uint16_t)(256u - 2u * (uint32_t)v);
    return (uint16_t)(128u - (64u * ((uint32_t)v - 64u) + 31u) / 63u);
}

/* Where the right tap sits, as TENTHS of the division of TIME it lands on:
 * 10 is T/1.0, 20 is T/2.0, 40 is T/4.0. The screen prints this rather than
 * the knob's own percentage, for the reason K_ROOM and K_FXPOLE print
 * through their mappers: a number taken from anywhere but the ratio the loop
 * runs on is a number that can disagree with it.
 *
 * Rounded, so the three landmarks are exact: 256 -> 10, 128 -> 20, 64 -> 40.
 */
static inline uint32_t fm1_fx_dly_spread_d10(uint8_t v)
{
    uint32_t r = fm1_fx_dly_spread(v);
    return (256u * 10u + r / 2u) / r;
}

/* THE SAME TAP PLACEMENT, AS A FRACTION OF TIME -- "1/2", "2/3", "3/4".
 *
 * WHY A FRACTION AND NOT THE RATIO. "T/2.0" is exact and it is what the
 * panel printed, but a decimal denominator is not how anyone counts a
 * rhythm, and the plugin was showing a bare 0..127 for this knob because
 * K_DMODE publishes neither a value set nor a name set. The owner asked for
 * the Serum spelling -- a fraction -- and this is where it comes from, so
 * that the panel and the plugin read the same words.
 *
 * IT IS AN APPROXIMATION AND IT SAYS SO. The knob is 128 continuous
 * positions and stays that way, so most of them do not land on any small
 * fraction at all: the exact value is r/256 with r coprime to 256 more
 * often than not, and "171/256" is a true answer nobody can read. So this
 * returns the NEAREST fraction with a denominator up to FM1_SPF_DMAX, and
 * returns 0 when that is not the value itself. Every caller must print the
 * difference -- ui_spread writes a leading '~' -- because an unmarked
 * approximation is exactly the class of lie K_CENTS and K_SLEW exist to
 * refuse. The landmarks are exact and unmarked: 1/1, 3/4, 1/2, 1/4.
 *
 * HOW CLOSE. The error is worst where the fractions are sparsest, which is
 * just under 1/1 and just over 1/4, and dsp/host/sync_probe.cc measures the
 * bound across all 128 positions rather than this comment asserting one.
 *
 * NO DIVISION IN THE LOOP, and none needed: comparing n1/d1 against n2/d2
 * for closeness to r/256 is a cross-multiply, and every product here is
 * under 4096. Runs on a display refresh, never in a block. */
#define FM1_SPF_DMAX 16u

/* How far off the printed fraction may be before it is marked, in percent
 * of the ratio. See the end of fm1_fx_dly_spread_frac for why it is 1 and
 * why that is a judgement rather than a measurement. */
#define FM1_SPF_MARK_PCT 1u

static inline uint8_t fm1_fx_dly_spread_frac(uint8_t v,
                                             uint8_t *num, uint8_t *den)
{
    uint32_t r = fm1_fx_dly_spread(v);
    uint32_t bn = 1u, bd = 1u, be = 0u;
    uint32_t d, first = 1u;

    for (d = 1u; d <= FM1_SPF_DMAX; d++) {
        uint32_t n = (r * d + 128u) / 256u;
        uint32_t e;
        if (n == 0u || n > d) continue;          /* the ratio is 0.25 .. 1 */
        e = (n * 256u > r * d) ? n * 256u - r * d : r * d - n * 256u;
        /* e is in units of 1/(256*d), so the comparison scales both. */
        if (first || e * bd < be * d) {
            bn = n; bd = d; be = e; first = 0u;
        }
    }

    *num = (uint8_t)bn;
    *den = (uint8_t)bd;

    /* CLOSE ENOUGH TO PRINT BARE? -- not "exact", and the difference is a
     * judgement rather than a fact, so it is written down here once.
     *
     * Marking every inexact position put a '~' on 116 of the 128, measured
     * by sync_probe.cc. A marker that is on ninety-one percent of a knob
     * is not a marker, it is texture: it stops being read, and the few
     * places where the label really is between two note values get the
     * same glyph as the ones that are a thousandth off. So the tilde is
     * spent only where the fraction is audibly not the thing it names.
     *
     * ONE PERCENT, AND IT IS A CHOICE, NOT A MEASUREMENT. It is roughly
     * where a tap placement inside a repeat stops being the rhythm that
     * was asked for -- far coarser than the 0.1% the delay's own rate
     * table interpolates to, and far finer than the 3.2% worst case this
     * function can produce. The probe prints how many positions it marks,
     * so the consequence of the number is visible rather than assumed.
     *
     * be is the absolute error in units of 1/(256*bd) and the value is
     * r/256, so the relative error is be/(bd*r) -- a comparison, no
     * division, and nothing wider than 32 bits. */
    return (uint8_t)(be * 100u <= (uint32_t)bd * r * FM1_SPF_MARK_PCT);
}

/* THE ONE SPELLING OF IT: "1/2", "3/4", "~2/3". Longest is "~16/16".
 *
 * Here rather than in fm1_enum.h because TWO surfaces need it -- the panel
 * and the descriptor the plugin reads -- and a shared `const char *` would
 * have to point at a static buffer that the second caller overwrites while
 * the first is still holding it. A formatter that writes into the caller's
 * own space cannot have that bug, and both ends still spell from one place.
 *
 * NO stdio. This header is plain arithmetic and runs on the device. */
#define FM1_SPF_STRMAX 8

static inline void fm1_fx_dly_spread_str(uint8_t v, char *out)
{
    uint8_t n = 1u, d = 1u;
    uint32_t i = 0u;

    if (!fm1_fx_dly_spread_frac(v, &n, &d)) out[i++] = '~';
    if (n >= 10u) out[i++] = (char)('0' + (uint32_t)n / 10u);
    out[i++] = (char)('0' + (uint32_t)n % 10u);
    out[i++] = '/';
    if (d >= 10u) out[i++] = (char)('0' + (uint32_t)d / 10u);
    out[i++] = (char)('0' + (uint32_t)d % 10u);
    out[i] = 0;
}

/* --- DELAY time, and the three rates that reach it ------------------------
 *
 * 371 ms was a slapback unit and nothing else. At 120 BPM a quarter note is
 * 500 ms, so there was no tempo at or below 161 BPM where a quarter-note
 * repeat could be dialled at all.
 *
 * The line cannot simply grow. Felucca, SLOOP and hortator all reach 1.49 s
 * by spending a 65536-sample line -- 128 KiB -- on ONE mono delay; ours is
 * 16384 and is shared with the chorus and the reverb, four times over, and
 * .pool has nothing like 128 KiB spare.
 *
 * SO THE LINE RUNS SLOWER FOR LONGER TIMES, which is JIANT's answer
 * (references/JIANT, fx.c dly_stage, GPL-3.0 -- read for the idea, not
 * copied). The same 16384 samples cover:
 *
 *     full rate   FS        0.37 s     full bandwidth
 *     half        FS >> 1   0.74 s     ~11 kHz
 *     quarter     FS >> 2   1.49 s     ~5.5 kHz
 *
 * Which is better than running at one lower rate throughout: a short
 * slapback keeps all its top, and only the long settings go dark -- which
 * is the direction a long delay wants anyway, since distant repeats should
 * sit behind the dry signal rather than fight it.
 *
 * THE EDGE MARGIN IS NOT TWO. It was, which is right for a linear
 * interpolator reading at the full rate and nothing else. JIANT records
 * what the shortfall costs at the longest time: the read wraps past the
 * oldest sample onto the newest, "the input leaked into the wet", measured
 * at -32 dB. Eight samples leaves room for the interpolator, the rate
 * stage's own rounding, and anything that later modulates the tap. */
#define FM1_FX_DMIN   441                       /* 10.0 ms */
#define FM1_FX_DEDGE  8u
#define FM1_FX_DMAXSH 2u                        /* the lowest rate: FS >> 2 */
/* The longest read at FS >> sh, in FULL-RATE samples. */
#define FM1_FX_DSPAN(sh) ((int32_t)((FM1_FX_LINE - FM1_FX_DEDGE) << (sh)))
#define FM1_FX_DMAX   FM1_FX_DSPAN(FM1_FX_DMAXSH)   /* 65504 = 1.485 s */

/* Q8 samples for a Q8 knob position, EXPONENTIAL -- about 4% a step.
 *
 * It was linear, over a range four times shorter, with the argument that a
 * delay is set against a tempo and wants even steps. Across 1.49 s that
 * same argument gives 11.6 ms a step and no way to dial a 20 ms slapback,
 * so it no longer holds. See scripts/gen_delay_table.py.
 *
 * Interpolated between table entries so the knob's fine layer (SHIFT, 1/256
 * of a step) still moves the tap -- a table read alone would quantise it
 * back to 128 positions and the fine edit would do nothing. */
static inline int32_t fm1_fx_delay_q8(int32_t q8)
{
    int32_t k, f, a, b;
    if (q8 < 0) q8 = 0;
    if (q8 > 127 << 8) q8 = 127 << 8;
    k = q8 >> 8;
    f = q8 & 255;
    a = (int32_t)fm1_fx_delay_tab[k];
    b = (int32_t)fm1_fx_delay_tab[k < 127 ? k + 1 : 127];
    return (a << 8) + (b - a) * f;
}

/* --- TEMPO SYNC -----------------------------------------------------------
 *
 * SYNC replaces what TIME MEANS with what the clock says. Slot 5 on the
 * delay is the switch; when it is off every line below is dead code and
 * TIME is exactly the knob it always was. When it is on, TIME stops being
 * a number of milliseconds and becomes a choice among the subdivisions
 * listed here -- see fm1_fx_sync_on and fm1_sy_from_knob below for why the
 * two readings share one byte.
 *
 * WHY A RATIO OF A QUARTER NOTE AND NOT A BPM NUMBER. The transport
 * measures frames per quarter directly (fm1_transport_fpq_q8); converting
 * that to BPM and back would divide twice, round twice, and arrive
 * somewhere near where it started. A subdivision is a rational multiple of
 * a quarter, so one multiply and one divide is the whole conversion and the
 * dotted and triplet values come out EXACT rather than nearly right.
 *
 * WHAT FITS. The line reaches 1.485 s (FM1_FX_DMAX), so the longest entry
 * here -- the whole bar -- runs out below 162 BPM, and a half note below
 * 81. fm1_fx_sync_q8 CLAMPS rather than refusing: a bar at 120 BPM asks for
 * 2 s and gets 1.485, which is wrong but is a delay rather than a silence,
 * and the UI can say so. Everything from 1/2 down is reachable at any tempo
 * a person would actually set.
 *
 * ORDER IS SHORTEST FIRST, so turning the knob up makes the delay longer,
 * which is the direction TIME already goes. */
enum {
    FM1_SY_OFF = 0,
    FM1_SY_32, FM1_SY_16T, FM1_SY_16, FM1_SY_8T, FM1_SY_16D,
    FM1_SY_8,  FM1_SY_4T,  FM1_SY_8D, FM1_SY_4,  FM1_SY_4D,
    FM1_SY_2,  FM1_SY_2D,  FM1_SY_1,
    FM1_SY_N
};

/* Numerator and denominator against ONE QUARTER NOTE. */
static const uint8_t FM1_SY_NUM[FM1_SY_N] = { 1, 1,1,1,1,3, 1,2,3,1,3, 2,3,4 };
static const uint8_t FM1_SY_DEN[FM1_SY_N] = { 1, 8,6,4,3,8, 2,3,4,1,2, 1,1,1 };

static const char *const FM1_SY_NAME[FM1_SY_N] = {
    "OFF",
    "1/32", "1/16T", "1/16", "1/8T", "1/16D",
    "1/8",  "1/4T",  "1/8D", "1/4",  "1/4D",
    "1/2",  "1/2D",  "1 BAR"
};

/* --- SYNC IS A SWITCH, AND THE TIME KNOB SAYS WHICH DIVISION -------------
 *
 * IT USED TO BE ONE CONTROL. SYNC held the subdivision -- fourteen bands
 * from OFF to 1 BAR spread across the knob -- and TIME went inert whenever
 * it was anything but OFF. That is defensible, and it is what shipped at
 * 0xED, but it spends a whole control saying one word and leaves the one
 * marked TIME dead. The owner put it plainly: SYNC should be "just 0/1 ...
 * and when it's on, time should show the actual division".
 *
 * So the pair now divides the way a hardware delay has always divided it:
 * SYNC says WHETHER, TIME says WHICH. One knob for the time, live in both
 * modes, reading milliseconds when free and a note value when not.
 *
 * NOTHING ON THE WIRE NARROWED. An FX slot is 0..127 for every type -- the
 * NAME and the KIND come from whatever is loaded, the RANGE does not -- so
 * a SYNC that declared max 1 would change a slot's range when the channel
 * switched type, and drag every automation lane bound to it with it. SYNC
 * is still a 0..127 control that happens to have two bands, which is
 * fm1_enum.h's own rule: a band is display information, not a type change.
 *
 * THE FREE TIME SURVIVES THE ROUND TRIP. Both readings come off the SAME
 * byte, so switching SYNC back off hands back the exact millisecond value
 * that was there before. There is no second store to drift out of step with
 * the first, and no "which one is showing" to get wrong. */
static inline uint8_t fm1_fx_sync_on(uint8_t v)
{
    return (uint8_t)(v >= 64u);
}

/* The TIME knob -- or an LFO's RATE -- to a subdivision, 1..FM1_SY_N-1.
 *
 * OFF IS NOT REACHABLE HERE, AND MUST NOT BE. Whether the clock is followed
 * is the switch's business; a TIME knob with a silent dead zone at the
 * bottom would be the old problem wearing the other knob's hat. So the
 * thirteen real divisions spread across the whole travel.
 *
 * Same shape as fm1_fx_room, and for the same reason: the UI, the quantiser
 * and the engine must all land on the same step boundaries, so exactly one
 * of them owns the arithmetic. */
static inline uint8_t fm1_sy_from_knob(uint8_t v)
{
    uint32_t n = ((uint32_t)v * (uint32_t)(FM1_SY_N - 1u)) / 128u;
    if (n >= (uint32_t)(FM1_SY_N - 1u)) n = (uint32_t)(FM1_SY_N - 2u);
    return (uint8_t)(n + 1u);
}

/* The synced time in Q8 FULL-RATE samples, or 0 if it cannot be had --
 * SYNC is off, or no clock has arrived yet. 0 is the caller's signal to
 * leave TIME alone, which is what makes an unplugged clock harmless rather
 * than silent.
 *
 * `fpq_q8` is frames per quarter in Q8, straight from the transport. The
 * guard below bounds it at 4 s a quarter -- 15 BPM, under anything a
 * transport sends -- which keeps num * fpq inside int32; taking the
 * numerator before the division is what keeps the triplets exact. */
static inline int32_t fm1_fx_sync_q8(uint32_t fpq_q8, uint8_t div)
{
    int32_t t;
    if (div == 0u || div >= (uint8_t)FM1_SY_N || fpq_q8 == 0u)
        return 0;
    if (fpq_q8 > (176400u << 8)) return 0;
    t = (int32_t)((fpq_q8 * FM1_SY_NUM[div]) / FM1_SY_DEN[div]);
    if (t < (FM1_FX_DMIN << 8)) t = FM1_FX_DMIN << 8;
    if (t > (FM1_FX_DMAX << 8)) t = FM1_FX_DMAX << 8;
    return t;
}

/* AN LFO'S PHASE INCREMENT FOR A SUBDIVISION, or 0 if it cannot be had.
 *
 * The LFO's phase is 32 bits over one cycle and `inc` is added once per
 * BLOCK of 256 frames, so:
 *
 *     period_frames = fpq_q8/256 * num/den
 *     period_blocks = period_frames / 256
 *     inc           = 2^32 / period_blocks  =  2^48 * den / (fpq_q8 * num)
 *
 * FLOAT, AND DELIBERATELY. That last expression needs a 64-bit divide and
 * dsp/target/check.sh bans __udivdi3 -- fm1_lfo_cur_inc's comment is about
 * the same wall. The FPU has been enabled since 2026-12-02 and does a
 * single-precision divide in one instruction, so the arithmetic that was
 * impossible in integers is a line of float that runs ONLY when the tempo
 * or the subdivision moves. Never in a block, never in a sample.
 *
 * PRECISION IS NOT A CONCERN HERE and it is worth saying why rather than
 * hoping: a float mantissa is 24 bits and the largest increment this
 * returns is about 6.6e8, so the quantisation is roughly 40 parts in
 * 660 million -- six parts per hundred million of an LFO period. The rate
 * table it sits beside interpolates to 0.1%, which is six thousand times
 * coarser, and its comment already says nobody hears that.
 *
 * int32_t ON THE WAY BACK, not a direct cast to unsigned: float-to-signed
 * is one hardware instruction, float-to-unsigned can land on a soft-float
 * helper the gate bans. 6.6e8 fits in int32 with room to spare. */
static inline uint32_t fm1_lfo_sync_inc(uint32_t fpq_q8, uint8_t div)
{
    float blocks, inc;
    if (div == 0u || div >= (uint8_t)FM1_SY_N || fpq_q8 == 0u)
        return 0u;
    if (fpq_q8 > (176400u << 8)) return 0u;         /* under 15 BPM: not a tempo */

    blocks = (float)fpq_q8 * (float)FM1_SY_NUM[div]
           / ((float)FM1_SY_DEN[div] * 65536.0f);
    if (blocks < 0.0001f) return 0u;
    inc = 4294967296.0f / blocks;

    /* A cycle shorter than two blocks is not an LFO, it is aliasing: the
     * phase would advance more than half a turn between the only samples
     * anything takes of it. 1/32 at 200 BPM is 6.5 blocks, so nothing
     * musical reaches this -- it is here for the tempo that arrives
     * garbled, not for a setting. */
    if (inc >= 2147483648.0f) return 2147483647u;
    if (inc < 1.0f) return 1u;
    return (uint32_t)(int32_t)inc;
}

/* Which rate a time needs: the highest one that reaches it.
 *
 * `cur` is the stage in use, and the hysteresis is JIANT's -- move back to
 * a faster rate only once the time is 1/32 inside its reach. Without it a
 * tap sitting on a boundary re-stages every time it wobbles, and each
 * change resamples the line. */
static inline uint32_t fm1_fx_delay_stage(int32_t samples, uint32_t cur)
{
    uint32_t s = samples <= FM1_FX_DSPAN(0) ? 0u
               : samples <= FM1_FX_DSPAN(1) ? 1u : 2u;
    if (s == 0u && cur > 0u && samples > FM1_FX_DSPAN(0) - (FM1_FX_DSPAN(0) >> 5))
        s = 1u;
    if (s == 1u && cur > 1u && samples > FM1_FX_DSPAN(1) - (FM1_FX_DSPAN(1) >> 5))
        s = 2u;
    return s;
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
#define FX_IS_VERB(t)   ((t) == FX_VERB)

/* DOES THIS TYPE READ THE SHARED 32 KiB LINE?
 *
 * Three of the ten do. The other seven -- the wire, the folder, the
 * overdrive, the width control, both filters and the crusher -- are
 * memoryless or carry a handful of words of state, and never load a sample
 * out of `line` at all.
 *
 * It matters because the line is CLEARED on a type change, and the clear is
 * the single most expensive thing a knob can cause: 16384 int16 writes,
 * measured at 49,155 instructions on pi32v2 -- 3.5% of a 256-frame block at
 * one instruction per cycle, and more on the device, which also has to
 * refill a 24 KB data cache the clear has just scrubbed. Paying that to
 * prepare a buffer the new effect will never open is pure loss, and it is
 * paid on seven of the ten entries in the ALGORITHM list.
 *
 * Asked by predicate rather than by arithmetic on the enum, for the reason
 * FX_IS_VERB above is: a test written as `t >= FX_DELAY` would silently
 * swallow whatever gets appended next. */
#define FX_USES_LINE(t) ((t) == FX_CHORUS || (t) == FX_DELAY || FX_IS_VERB(t))

/* WHAT A SLOT IS CALLED, ONCE THE CHANNEL'S OWN STATE IS TAKEN INTO ACCOUNT.
 *
 * FM1_FX_PN above answers "what does slot k mean on type t", and for nine of
 * the ten types that is the whole question. The reverb has a second one: two
 * of its sixteen slots are live only in SOME ROOMS, because the SHIMMER room
 * is not a fourth geometry but a character laid over the plate.
 *
 *   DAMP   (slot 3) -- fx_chan_set_slot_q8 case 3 refuses to touch rv_klp
 *                      when the room is SHIMMER; SHIMMER's damping is PINNED
 *                      to FM1_RV_KLPS.
 *   SHIMMR (slot 5) -- case 5 refuses to touch rv_shim when the room is
 *                      anything else; there is no octave shifter to set.
 *
 * So on a reverb exactly one of those two knobs is always inert, and until
 * this function existed the panel drew both of them live, with a percentage
 * under each, in every room. That is the DELAY'S DEAD DAMP KNOB AGAIN -- the
 * one that reached fx_chan_set_p3, which acts only for FX_LP and FX_HP, so
 * the delay's damping stayed at its init value for every patch ever dialled
 * while the screen printed a number for it. Shipping that fault a second
 * time with the cause already written down three screens up would be hard to
 * defend.
 *
 * THE DASH, NOT A FIX TO THE ENGINE. Making the dead knob do something was
 * the other option and it is the wrong one twice over. SHIMMER's pinned
 * damping is what makes its tail saturate instead of running away -- it is
 * the reason that room sounds like itself -- and FM1_RV_RT60CS's SHIMMER row
 * was MEASURED with klp pinned, so unpinning it would silently invalidate
 * seventeen calibrated anchors and the decay time the panel prints from
 * them. Inventing a use for SHIMMR in a hall has no such excuse but no
 * meaning either. The honest statement is the one the panel already has a
 * convention for: "----", the same four characters every slot a type does
 * not use is drawn with, greyed, with no value under it.
 *
 * THE STORED BYTE IS UNTOUCHED, deliberately. c->p[3] keeps whatever DAMP
 * was last set to while the room is SHIMMER, and case 1 re-applies it the
 * moment the room moves away -- so a dash is a knob that is not connected
 * right now, not a knob whose setting has been thrown away.
 *
 * `room_knob` is the RAW slot-1 byte, not a room index: every caller has the
 * knob to hand and fm1_fx_room is the one place that maps it. */
static inline const char *fm1_fx_pname(uint8_t type, uint8_t slot,
                                       uint8_t room_knob)
{
    if (type >= FX_NTYPES || slot >= FM1_FX_NPARM) return "----";
    if (FX_IS_VERB(type)) {
        uint8_t room = fm1_fx_room(room_knob);
        if (slot == 3 && room == RV_SHIMMER) return "----";
        if (slot == 5 && room != RV_SHIMMER) return "----";
    }
    return FM1_FX_PN[type][slot];
}

#define DEST_IS_FX(d)   ((d) >= DEST_FX1  && (d) < DEST_FX1  + FM1_FX_CHANS)
#define DEST_IS_MIX(d)  ((d) >= DEST_MIX1 && (d) < DEST_MIX1 + FM1_MIX_CHANS)
#define DEST_FX_IDX(d)  ((uint32_t)((d) - DEST_FX1))
#define DEST_MIX_IDX(d) ((uint32_t)((d) - DEST_MIX1))

#endif /* FM1_ROUTE_H */
