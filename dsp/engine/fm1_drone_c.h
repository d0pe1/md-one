/* SPDX-License-Identifier: MIT
 *
 * A C interface to the drone engine.
 *
 * The firmware application is C (Dinghy's platform is a C unity build); the
 * engine is C++ because Braids is. This is the seam between them -- the only
 * place the two meet, so neither has to accommodate the other.
 *
 * Audio note: Dinghy's app_audio() hands out int32_t stereo frames and expects
 * the app to ADD to them (docs/API.md). The engine renders int16_t, so the
 * render entry point here does the widening add.
 */
#ifndef FM1_DRONE_C_H
#define FM1_DRONE_C_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Mirrors of the parameter indices, so the C app does not need the C++ header.
 * fm1_drone_c.cc static_asserts these against the real enum. */
#define FD_P_SHAPE        0
#define FD_P_TIMBRE       1
#define FD_P_COLOR        2
#define FD_P_FM           3     /* drift -> pitch,  bipolar, 64 = none */
#define FD_P_MOD          4     /* drift -> timbre, bipolar, 64 = none */
#define FD_P_DRIFT_RATE   5
#define FD_P_OCTAVE       6
#define FD_P_DETUNE       7
#define FD_P_GLIDE        8
/* Two multimode filters, four parameters each. These replaced the three
 * CMBTUNE/CMBFB/CMBMIX parameters: the comb is now a filter MODE, not a
 * separate block (dsp/engine/fm1_filter.h). */
#define FD_P_F1_TYPE      9
#define FD_P_F1_CUT      10
#define FD_P_F1_RES      11
#define FD_P_F1_MIX      12
#define FD_P_F2_TYPE     13
#define FD_P_F2_CUT      14
#define FD_P_F2_RES      15
#define FD_P_F2_MIX      16
/* Channel EQ: three multimode bands, five controls each (MODE, FREQ, GAIN,
 * RES, MIX). FD_P_EQ(b, j) addresses band b (0..2), control j. */
#define FD_P_EQ_BASE     17
#define FD_P_EQ_STRIDE    5
#define FD_P_EQ(b, j)    (FD_P_EQ_BASE + (b) * FD_P_EQ_STRIDE + (j))
#define FD_P_EQ_MODE      0
#define FD_P_EQ_FRQ       1
#define FD_P_EQ_GAIN      2
#define FD_P_EQ_RES       3
#define FD_P_EQ_MIX       4
#define FD_EQ_BANDS       3

/* Band modes. 0 is the additive shape, 1 the subtractive one; which it means
 * depends on the band -- see FM1_EQ_MODE_NAME in fm1_eq.h. */
#define FD_EQB_SHELF      0     /* low and high bands */
#define FD_EQB_PASS       1     /* low -> highpass, high -> lowpass */
#define FD_EQB_PEAK       0     /* mid band */
#define FD_EQB_NOTCH      1

#define FD_P_DRIVE       32
/* VCA envelope, AHDSR. Every time segment spans ~2 ms .. ~32 s; SUSTAIN is
 * a level, not a time. */
#define FD_P_ATTACK      33
#define FD_P_HOLD        34
#define FD_P_DECAY       35
#define FD_P_SUSTAIN     36
#define FD_P_RELEASE     37
#define FD_P_LEVEL       38
#define FD_P_PAN         39
#define FD_P_MONO        40     /* collapse to centre, ignoring PAN */
/* Four output cables per voice: DEST then GAIN, four times. The first
 * keeps the name FD_P_DEST -- it is still the primary cable. */
#define FD_P_OUT_BASE    FD_P_DEST
#define FD_P_OUT_STRIDE   2
#define FD_P_OUT(n, j)   (FD_P_OUT_BASE + (n) * FD_P_OUT_STRIDE + (j))
#define FD_P_OUT_DEST     0
#define FD_P_OUT_GAIN     1
#define FD_NODE_OUTS      4

#define FD_P_DEST        41     /* FD_DEST_* -- this voice's one cable out */

/* The per-voice modulation block used to be the eighteen parameters from 49
 * upward. It is gone -- the matrix is thirty-two GLOBAL slots now, at
 * FD_G_MD_BASE below -- and everything from 49 up moved down by eighteen. */

/* Two insert slots per voice, between the filters: TYPE, P1, P2, MIX.
 * FD_P_SL(n, j) addresses slot n (0..1), control j. This is where the comb
 * and the resonator went when they stopped being filter modes. */
#define FD_P_SL_BASE     51
#define FD_P_SL_STRIDE    4
#define FD_P_SL(n, j)    (FD_P_SL_BASE + (n) * FD_P_SL_STRIDE + (j))
#define FD_P_SL_TYPE      0
#define FD_P_SL_P1        1
#define FD_P_SL_P2        2
#define FD_P_SL_MIX       3
#define FD_SLOTS          2

/* Slot types, mirroring the SL_* enum in fm1_slot.h. */
#define FD_SL_OFF         0
#define FD_SL_DRIVE       1
#define FD_SL_RESO        2
#define FD_SL_COMB        3
#define FD_SL_FOLD        4
#define FD_SL_NTYPES      5

/* SLOPE, one per filter: 0 = 6 dB, 1 = 12 dB, 2 = 24 dB per octave. */
#define FD_P_F1_POLE     49
#define FD_P_F2_POLE     50
#define FD_FP_6           0
#define FD_FP_12          1
#define FD_FP_24          2
#define FD_MD_SRC_NONE    0
#define FD_MD_SRC_LFO1    1
#define FD_MD_SRC_DRIFT   5
#define FD_MD_SRC_ENV     6
#define FD_MD_SRC_EN1     7
#define FD_MD_SRC_VEL    11
#define FD_MD_SRC_KEY    12
/* The note's random and its quantised twin, appended. See fm1_params.h for
 * why they are bipolar, why they draw twice off one stream, and what the
 * seven levels are for. */
#define FD_MD_SRC_RND    13
#define FD_MD_SRC_RNDQ   14
/* The four MACRO knobs (the GLO > MACRO page). A hand is a source too. */
#define FD_MD_SRC_MACRO1 15
#define FD_MD_SRC_MACRO4 18
#define FD_MD_SRC_COUNT  19

/* What a matrix slot can reach inside ONE voice. Sixteen of these, and the
 * target map below addresses them per voice and all at once.
 *
 * SL1/SL2 ARE NOW SL1P1/SL2P1. They always named a slot rather than a
 * parameter and always reached only P1; the second half of each slot is
 * reachable now, so each says which. */
#define FD_MD_PITCH       0
#define FD_MD_TIMBRE      1
#define FD_MD_COLOR       2
#define FD_MD_LEVEL       3
#define FD_MD_F1CUT       4
#define FD_MD_F2CUT       5
#define FD_MD_SL1P1       6
#define FD_MD_SL2P1       7
#define FD_MD_PAN         8
#define FD_MD_FM          9
#define FD_MD_MOD        10
#define FD_MD_F1RES      11
#define FD_MD_F2RES      12
#define FD_MD_DRIVE      13
#define FD_MD_SL1P2      14
#define FD_MD_SL2P2      15
#define FD_MD_NDEST      16

/* Appended at the end of the enum on purpose -- see fm1_params.h. */
#define FD_P_ENV_MODE    59
/* The VCA envelope's curves, appended: the modulation envelopes have had
 * them all along and this one did not, though it is the same fm1_env_t. */
#define FD_P_ENV_ACRV    60
#define FD_P_ENV_RCRV    61
/* The Plaits string's STRUCTURE. Only shape 48 reads it; on the other
 * forty-eight it is stored and ignored. */
#define FD_P_STRUCT      62

/* The glide's shape, K_CURVE: 0 logarithmic, 64 linear, 127 exponential.
 * Appended beside STRUCT rather than beside GLIDE for the reason every late
 * addition here is appended -- these are literals and renumbering them
 * renumbers the patch. */
#define FD_P_GLIDE_CRV   63

#define FD_NPARAM        64

/* Envelope modes, mirroring the ENV_M_* enum in fm1_env.h. DRONE ignores a
 * key release; the other two hand it back to the player. */
#define FD_ENV_M_DRONE    0
#define FD_ENV_M_ANALOG   1
#define FD_ENV_M_DIGITAL  2

/* Filter modes, mirroring the F_* enum in fm1_filter.h. */
#define FD_F_OFF          0
#define FD_F_LP           1
#define FD_F_BP           2
#define FD_F_HP           3
#define FD_F_NOTCH        4
#define FD_F_NMODES       5

#define FD_G_MASTER       0
#define FD_G_SPREAD       1
#define FD_G_HAAS         2

/* The FX patchbay: four effect channels, five controls each (TYPE, P1, P2,
 * MIX, DEST). FD_G_FX(n, j) addresses channel n, control j. */
#define FD_G_FX_BASE      3
#define FD_G_FX_STRIDE   25
#define FD_G_FX(n, j)     (FD_G_FX_BASE + (n) * FD_G_FX_STRIDE + (j))
#define FD_G_FX_TYPE      0
#define FD_G_FX_DEST      1
/* SIXTEEN SLOTS. FD_G_FX_P(k) is slot k, 1-based; slot 1 is MIX for every
 * type and the rest mean whatever the TYPE says (FM1_FX_PN in
 * fm1_route.h). */
#define FD_G_FX_P1        9
#define FD_G_FX_P(k)      (FD_G_FX_P1 + (k) - 1)
#define FD_FX_NPARM      16

/* Cable c of effect channel n: DEST then GAIN, four times, from G_FX_DEST. */
#define FD_G_FX_OUT(n, c, j) (FD_G_FX(n, FD_G_FX_DEST) + (c) * 2 + (j))

/* Four LFOs, NINE controls each. FD_G_LFO(n, j) addresses LFO n, control j.
 *
 * The stride went 8 -> 9 when SLEW was added, and that is the move that
 * renumbered every global below -- the envelopes, the mix buses, the whole
 * matrix and OUT GAIN all slid up by four. It is the reason PATCH_MAGIC is
 * 0xE8 and the reason tools/fm1_patch_e7_to_e8.py exists. */
#define FD_G_LFO_BASE    103
#define FD_G_LFO_STRIDE  10
#define FD_G_LFO(n, j)   (FD_G_LFO_BASE + (n) * FD_G_LFO_STRIDE + (j))
#define FD_G_LFO_RATE     0
#define FD_G_LFO_AMT      1
#define FD_G_LFO_PHASE    2
#define FD_G_LFO_MODE     3
#define FD_G_LFO_SLEW     8
#define FD_G_LFO_SYNC     9
#define FD_LFOS           4
/* +8 for the four mix buses (LEVEL, PAN), appended after the LFOs. */
/* Four modulation envelopes, nine controls each, between the LFOs and
 * the mix buses. */
#define FD_G_EN_BASE     143
#define FD_G_EN_STRIDE   10
#define FD_G_EN(n, j)    (FD_G_EN_BASE + (n) * FD_G_EN_STRIDE + (j))
#define FD_MOD_ENVS       4

#define FD_G_MIX_BASE    183
#define FD_G_MIX_STRIDE   2
#define FD_G_MIX(n, j)   (FD_G_MIX_BASE + (n) * FD_G_MIX_STRIDE + (j))
#define FD_G_MIX_LEVEL    0
#define FD_G_MIX_PAN      1

/* THE MODULATION MATRIX: thirty-two slots of SOURCE, TARGET, CURVE, AMOUNT,
 * the tail of the global table. FD_G_MD(n, j) addresses slot n, control j.
 *
 * Global rather than per-voice, which is why the eighteen per-voice
 * parameters above vanished: a slot NAMES its target, so one of these can
 * reach a voice, an effect channel, a mix bus or the master. */
#define FD_G_MD_BASE     191
#define FD_G_MD_STRIDE     4
#define FD_G_MD(n, j)    (FD_G_MD_BASE + (n) * FD_G_MD_STRIDE + (j))
#define FD_G_MD_SRC        0
#define FD_G_MD_TGT        1
#define FD_G_MD_CRV        2
#define FD_G_MD_AMT        3
#define FD_MD_SLOTS       32

/* The target map, mirroring MT_* in fm1_params.h. A target is ONE byte:
 * zero is unrouted, then three voices of SIXTEEN destinations, then one ALL
 * run of sixteen, then four effect channels of SIXTEEN -- one per slot, so
 * the matrix can reach a reverb's DECAY and a delay's SPREAD -- then four mix
 * buses of two, and master, spread and gain.
 *
 * These moved twice, and both moves are unreleased. First when the FX run
 * went from three slots to sixteen, then when the VOICE run went from nine
 * destinations to sixteen -- FM, MOD, the two filter resonances, DRIVE and
 * the two insert slots' P2. The second move is the wider one: it repoints
 * every stored TARGET byte above 9, where the first only reached above 36.
 * See the migration note on PATCH_MAGIC in firmware/src/drone.c.
 *
 * THEN THE MODULATORS THEMSELVES -- four LFOs of SIX controls, four
 * modulation envelopes of seven, three VCA envelopes of five. APPENDED, and
 * that is the whole of why the move above it did not happen again: every
 * base below is the number it has always been, so every TARGET byte in
 * every saved patch still names what it named and there is no migration
 * and no PATCH_MAGIC bump. Specifically, the VCA envelope is its OWN
 * category and not five more voice destinations -- widening the voice run
 * would have shifted every V2 and V3 target, which is exactly the move the
 * paragraph above is still apologising for.
 *
 * 206 is the largest target and the byte holds 255, so there is room for
 * another forty-odd before the TYPE is the limit. The SHIFT ladder is the
 * nearer ceiling: see FM1_MTJUMP in fm1_params.h. */
#define FD_MT_NONE         0
#define FD_MT_VBASE        1
#define FD_MT_ABASE       49
#define FD_MT_FBASE       65
#define FD_MT_MBASE      129
#define FD_MT_GBASE      137
#define FD_MT_LBASE      140
#define FD_MT_EBASE      164
#define FD_MT_CBASE      192
#define FD_MT_NTARGET    207

/* Curves, mirroring MC_* in fm1_params.h. */
#define FD_MC_LIN          0
#define FD_MC_EXP          1
#define FD_MC_LOG          2
#define FD_MC_S            3
#define FD_MC_UNI          4
#define FD_MC_ABS          5
#define FD_MC_NCURVE       6

/* A GLOBAL PARAMETER INDEX IS A uint16_t above, not a uint8_t.
 *
 * It was a byte until the modulation matrix took this count to exactly 255,
 * the last value that fits. Widening it is what unblocked a third effect
 * parameter, the reverb's room selector and a tempo division for the delay.
 * A uint8_t left anywhere on the path truncates silently: 256 becomes 0 and
 * the engine writes G_MASTER. The VALUE stays a byte. */
/* OUT GAIN, appended at the very end rather than beside FD_G_MASTER: every
 * index here is a stored patch byte, and inserting would renumber 300-odd
 * of them. See the note on G_GAIN in fm1_params.h. */
#define FD_G_GAIN        319

/* THE CHANNEL MAP AND THE VOICE MODE, appended after G_GAIN. Contiguous and
 * in voice order, because drone.c indexes the map as FD_G_V1_CH + voice and
 * fm1_drone.cc static_asserts that it may. */
#define FD_G_V1_CH       320
#define FD_G_V2_CH       321
#define FD_G_V3_CH       322
#define FD_G_VOICE_MODE  323

/* THE NOTE MODES AND THE NOTE PRIORITY, appended after the four macros
 * (320..323). Contiguous and in voice order for the same reason the channel
 * map is: drone.c indexes them as FD_G_V1_NOTE + voice, and fm1_drone.cc
 * static_asserts that it may. */
#define FD_G_V1_NOTE     328
#define FD_G_V2_NOTE     329
#define FD_G_V3_NOTE     330
#define FD_G_NOTE_PRIO   331
#define FD_NGPARAM       332

/* What a voice does with a note that arrives while one is still held.
 * Mirrors NM_* in fm1_params.h. */
#define FD_NM_RETRIG     0
#define FD_NM_LEGATO     1
#define FD_NM_SLIDE      2

/* Which held note comes back when another is released. Mirrors NP_*. */
#define FD_NP_LAST       0
#define FD_NP_LOW        1
#define FD_NP_HIGH       2

/* A channel setting: 0 is OFF, 1..16 are the channels, 17 is OMNI. */
#define FD_MIDICH_OFF    0
#define FD_MIDICH_OMNI   17

/* How voices sharing one channel divide a note, mirroring VM_* . */
#define FD_VM_UNISON     0
#define FD_VM_CYCLE      1
#define FD_VM_RANDOM     2

/* LFO shapes, mirroring the LFO_* enum in fm1_lfo.h. */
#define FD_LFO_TRI        0
#define FD_LFO_SAW        1
#define FD_LFO_RAMP       2
#define FD_LFO_SQR        3
#define FD_LFO_SH         4
/* SINE went in at the front, so every wave index moved up one. */
#define FD_LFO_SINE       0
#define FD_LFO_SMOOTH     6
#define FD_LFO_NMODES     7

/* Routing targets, mirroring the DEST_* enum in fm1_rack.h. One value, one
 * cable. Used by both FD_P_DEST and FD_G_FX(n, FD_G_FX_DEST). */
#define FD_DEST_OFF       0
#define FD_DEST_FX1       1
#define FD_DEST_FX2       2
#define FD_DEST_FX3       3
#define FD_DEST_FX4       4
#define FD_DEST_MIX1      5
#define FD_DEST_OUT       9
#define FD_DEST_NDEST    10
#define FD_MIX_CHANS      4

/* Effect types, mirroring the FX_* enum in fm1_rack.h. */
#define FD_FX_NONE        0
#define FD_FX_CHORUS      1
#define FD_FX_FOLD        2
#define FD_FX_DRIVE       3
#define FD_FX_WIDTH       4
#define FD_FX_LP          5
#define FD_FX_HP          6
#define FD_FX_CRUSH       7
#define FD_FX_DELAY       8
/* ONE reverb. HALL, PLATE and SHIMMER were three TYPES and are a
 * parameter now -- they share one delay line and could never coexist, so
 * three entries were three mutually exclusive choices pretending not to
 * be. */
#define FD_FX_VERB        9
#define FD_FX_NTYPES     10

/* Mirrors FM1_VOICES in fm1_drone.h, which carries the reason it is three.
 * fm1_drone_c.cc static_asserts the pair. */
#define FD_VOICES         3

void fm1_drone_init(void);

/* `vel` is the MIDI note-on velocity, 1..127, and it is a REQUIRED argument
 * rather than an optional one: a velocity that defaults is a velocity a
 * caller forgets, and the one thing MD_SRC_VEL cannot survive is a note that
 * arrives claiming to be as hard as the last one. Callers that are not a
 * MIDI note -- the boot patch, a patch load, the panel's own keys -- pass
 * 100, which is what drone.c already transmits for a panel key. */
void fm1_drone_note_on(uint8_t voice, uint8_t note, uint8_t vel);
void fm1_drone_note_off(uint8_t voice);
void fm1_drone_strike(uint8_t voice);

/* THE SAME, WITH THE TICK THE EVENT WAS RECEIVED AT.
 *
 * Everything above takes the clock AT THE CALL, which is right for a gesture
 * that is handed over the moment it happens -- a panel key, a patch load, a
 * bridge frame. USB MIDI is not one of those: it arrives in the 10 kHz poll
 * and waits in a ring until the main loop gets to it, so the call is as late
 * as the longest repaint. These take the real arrival instead, and the
 * engine turns it into a sample offset inside the block
 * (dsp/shared/fm1_clock.h). `when` of 0 means "now", so passing 0 is exactly
 * the call above.
 *
 * Only the two kinds a played note needs. A strike and a note-off have no
 * stamped source on this instrument today; when one appears it gets a
 * variant here rather than a sticky "the next call is at T", which would be
 * a mode and modes get left switched on. */
void fm1_drone_note_on_at(uint8_t voice, uint8_t note, uint8_t vel,
                          uint32_t when);
void fm1_drone_set_gate_at(uint8_t voice, uint8_t on, uint32_t when);

/* Metering and the SUM page's trace. */
uint8_t fm1_drone_mix_meter(uint8_t ch);    /* a mixer channel, 0..127 */
uint8_t fm1_drone_sum_meter(void);
int32_t fm1_drone_env_value(uint8_t n);   /* Q15, a modulation envelope */
uint8_t fm1_drone_env_stage_mod(uint8_t n);  /* FD_ENV_* */
#define FD_G_EN_ATK   0
#define FD_G_EN_HOLD  1
#define FD_G_EN_DEC   2
#define FD_G_EN_SUS   3
#define FD_G_EN_REL   4
/* The curves, mirrored so the UI can DRAW the shape it is editing: linear at
 * 0, exponential at 127. ACRV shapes the rising segment, RCRV every falling
 * one -- which is what fm1_env.h picks between on stage, not per segment. */
#define FD_G_EN_ACRV  5
#define FD_G_EN_RCRV  6
/* POLARITY, LFP_*. POS is the native stroke and the default; NEG is the
 * same stroke downward, BI stretches 0..+1 across -1..+1. The mapping is
 * the MIRROR of an LFO's because an envelope starts unipolar -- see
 * G_EN_POL in fm1_params.h. */
#define FD_G_EN_POL   9
                                 /* the sum, after master, 0..127 */
uint8_t fm1_drone_scope(uint8_t i);         /* oldest first, 0..255 */
#define FD_SCOPE_POINTS 120

/* Mute/unmute without re-striking -- what mute and solo need. */
void fm1_drone_set_gate(uint8_t voice, uint8_t on);

/* THE MIDI TEMPO, frames per quarter note in Q8, 0 if no clock is running.
 * Feeds the delay's SYNC slot; see Drone::SetTempo. Safe on every pulse. */
void    fm1_drone_set_tempo(uint32_t fpq_q8);

void    fm1_drone_set_param(uint8_t voice, uint8_t param, uint8_t value);
uint8_t fm1_drone_get_param(uint8_t voice, uint8_t param);

/* Fine editing, for the UI's precision gesture. `delta` is in SIXTEENTH-BIT
 * steps, 256 to a coarse one; `snap` rounds to the coarse grid in the
 * direction of travel first, which is what a plain turn does. */
uint8_t fm1_drone_nudge_param(uint8_t voice, uint8_t param, int32_t delta,
                              int snap);
/* Would fine editing reach anything here? False for enums, for times, and
 * for the filters, whose table is indexed by MIDI note and so already has
 * exactly seven bits of resolution. */
uint8_t fm1_drone_nudge_global(uint16_t param, int32_t delta, int snap);
int     fm1_drone_has_fine(uint8_t param);
int     fm1_drone_has_fine_global(uint16_t param);
uint8_t fm1_drone_get_fine_global(uint16_t param);
uint8_t fm1_drone_get_fine(uint8_t voice, uint8_t param);
void    fm1_drone_set_fine(uint8_t voice, uint8_t param, uint8_t frac);
void    fm1_drone_set_global(uint16_t param, uint8_t value);
/* The UI has to SHOW a global, not only set one -- without this the FX and
 * GLO pages could edit values they could not display. */
uint8_t fm1_drone_get_global(uint16_t param);

/* Continuous parameters are slewed toward their target over ~45 ms, so a
 * 7-bit step does not click. Call this after setting MANY at once -- loading
 * a patch is not a knob turn, and hearing 42 parameters slide into place is
 * a glitch rather than a feature. */
void fm1_drone_snap_params(void);

/* Which envelope segment voice v is in: FD_ENV_*. The ENV page marks it on
 * the curve -- on a drone machine an envelope is often minutes long, so
 * "where am I" is a real question. */
uint8_t fm1_drone_env_stage(uint8_t voice);

/* LFO n's output right now, -32768..32767, already scaled by AMOUNT. The LFO
 * page draws it moving: a modulator you cannot see is one you have to guess
 * at, and at 0.1 Hz guessing takes ten seconds a go. */
int16_t fm1_drone_lfo_value(uint8_t n);

/* WHERE A MODULATION SOURCE IS RIGHT NOW, -32768..32767, BEFORE any matrix
 * slot's curve or amount. `src` is an FD_MD_SRC_* ; `voice` matters only to
 * the per-voice sources (the VCA envelope, DRIFT, VEL, KEY, the note
 * randoms) and is ignored by the LFOs and the four modulation envelopes.
 *
 * fm1_drone_mod_value() above answers the other question -- what one SLOT
 * is delivering. A host that already knows the matrix derives every ring
 * from eleven of these instead of asking per row. */
int16_t fm1_drone_src_value(uint8_t src, uint8_t voice);

/* WHAT MATRIX SLOT n IS DELIVERING RIGHT NOW, -32768..32767: its source,
 * through its curve, scaled by its amount. Zero for an unrouted slot.
 *
 * The same expression the engine modulates with, not a reconstruction of it
 * -- the MOD page's old bar rebuilt the arithmetic from the LFO value and
 * the depth, so it drew nothing at all for a drift or an envelope source and
 * drew the wrong thing once curves existed.
 *
 * This is the control that makes a thirty-two row table usable: a source and
 * an amount say a connection EXISTS, and on a hundred-second LFO only the
 * bar says whether it is doing anything. */
int16_t fm1_drone_mod_value(uint8_t slot);

/* THE RENDER SPLIT. `voices_here` is how many voices the calling core
 * renders itself; the rest are handed to whatever was bound through
 * fm1_par_bind (dsp/shared/fm1_par.h). FD_VOICES hands nothing over and is
 * the default, so an engine nobody tells otherwise behaves exactly as it did
 * before a second core existed -- which must stay true, because some FM-1s
 * cannot run theirs.
 *
 * Takes effect on the next block. */
void    fm1_drone_set_split(uint8_t voices_here);
uint8_t fm1_drone_split(void);

/* THE FX RACK, PIPELINED ONTO THE WORKER -- AND ONE BLOCK OF LATENCY.
 *
 * The rack eats what the voices produce, so the only way it ever runs
 * BESIDE a voice is for it to run on the previous block. That is 5.804 ms
 * at 44.1 kHz, applied uniformly to the dry path as well as the wet one, in
 * exchange for the rack's whole cost leaving this core.
 *
 * Measured on the device, `3V +4FX`, split 2/1: the rack is 28 of the 84
 * points, and moving it takes the peak to about 57. Whether that trade is
 * worth 5.8 ms is a listening decision, which is why this is a switch and
 * why it is OFF at boot.
 *
 * `fm1_drone_pipeline` is what was ASKED for. `fm1_drone_pipe_live` is what
 * the last block managed -- they differ whenever there is no worker, no
 * split, or core 1 has been held after a lost job, and in all of those the
 * rack runs here, on this block, with no added latency at all. */
void    fm1_drone_set_pipeline(uint8_t on);
uint8_t fm1_drone_pipeline(void);
uint8_t fm1_drone_pipe_live(void);

/* Mirrors of the ENV_* enum in fm1_env.h, in the order the curve draws. */
#define FD_ENV_IDLE     0
#define FD_ENV_ATTACK   1
#define FD_ENV_HOLD     2
#define FD_ENV_DECAY    3
#define FD_ENV_SUSTAIN  4
#define FD_ENV_RELEASE  5
#define FD_ENV_STAGES   6

/* Post-fader peak for voice v, 0..127, with a slow fall. For the mixer
 * meters. */
uint8_t fm1_drone_meter(uint8_t voice);

/* Non-zero while voice v has recently reached full scale -- the meter is
 * drawn entirely red. Held about half a second. */
uint8_t fm1_drone_clipping(uint8_t voice);

/* The label for a parameter, for the screen. Never NULL. */
const char *fm1_drone_param_name(uint8_t param);

/* MIDI control change -> parameter. channel is 0-based:
 *
 *   0..2    the voices (3 is reserved for a fourth and does nothing)
 *   4..6    the GLOBAL PAGES: every one of the 308 globals, addressed as
 *           page = idx / 118, slot = idx % 118, the slot mapped to a CC
 *           number that is not one of the reserved ten (0, 32, 120-127).
 *           See docs/dsp/HOST_CONTROL.md section 4.
 *   15      the LEGACY global page, unchanged: CC 7 is MASTER and the rest
 *           are cc = idx + 19 up to index 108. It overlaps the pages on
 *           purpose -- its General MIDI pins are what make a generic
 *           controller useful with nothing configured -- and it keeps the
 *           reserved-number collision the pages do not have.
 *
 * Returns 1 if the message was consumed. A reserved CC on a page is NOT
 * consumed, which is what leaves CC 123 free to be All Notes Off. */
int fm1_drone_midi_cc(uint8_t channel, uint8_t cc, uint8_t value);

/* Add n stereo frames to out (L R L R ...), as app_audio() expects. */
void fm1_drone_render_add(int32_t *out, uint32_t n);

#ifdef __cplusplus
}
#endif

#endif /* FM1_DRONE_C_H */
