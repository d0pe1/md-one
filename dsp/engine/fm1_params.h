/* SPDX-License-Identifier: MIT
 *
 * The parameter table for the drone engine.
 *
 * One table drives the screen label, the range, the default, the display
 * formatting and the MIDI CC number. Nothing is addressable in two places, so
 * the CC map, the UI and the patch format cannot drift apart.
 *
 * The shape is taken from obervave's obv_params.h (GPL-3.0, zvenson) -- the
 * IDEA of a pdef_t table with auto-assigned CCs. No code is copied; this file
 * is written from scratch and is MIT, so the engine stays reusable. See
 * docs/LICENSE_REGISTER.md.
 *
 * Layout and CC assignments: docs/MIDI_SPEC.md.
 */
#ifndef FM1_PARAMS_H
#define FM1_PARAMS_H

#include <stdint.h>

/* --- per-voice parameters (MIDI channels 1-4) --------------------------- */
/* The first six mirror Braids' own panel, minus FINE and COARSE: pitch comes
 * from the keys and OCTAVE here, so a tuning knob would be redundant.
 *
 * On the module FM and MODULATION are ATTENUVERTERS for CV inputs -- FM
 * scales a pitch CV, MODULATION scales a TIMBRE CV. The FM-1 has no CV jacks,
 * but it has an internal modulation source: the slow drift. So those two
 * knobs set how deeply the drift reaches pitch and timbre, keeping the
 * module's layout and meaning without the jacks. Both are bipolar with 64 as
 * no modulation, as an attenuverter's centre detent is. */
enum {
    P_SHAPE, P_TIMBRE, P_COLOR,
    P_FM,                   /* drift -> pitch,  bipolar, 64 = none */
    P_MOD,                  /* drift -> timbre, bipolar, 64 = none */
    P_DRIFT_RATE,           /* how fast the drift wanders, shared by both */
    P_OCTAVE, P_DETUNE, P_GLIDE,
    /* Two multimode filters: OSC -> F1 -> VCA -> F2 -> pan. Both run the same
     * mode list (fm1_filter.h), which includes COMB and RESO -- so the three
     * old CMBTUNE/CMBFB/CMBMIX parameters are gone, folded into a filter that
     * happens to be in comb mode. Four parameters each, which is exactly one
     * Page of the UX taxonomy. */
    P_F1_TYPE, P_F1_CUT, P_F1_RES, P_F1_MIX,
    P_F2_TYPE, P_F2_CUT, P_F2_RES, P_F2_MIX,
    /* Channel EQ (fm1_eq.h): three multimode bands, five controls each --
     * MODE, FREQ, GAIN, RES, MIX. One Page of four knobs plus the mode on
     * ALGORITHM, with SELECT choosing which band the knobs drive. */
    P_EQ1_MODE, P_EQ1_FRQ, P_EQ1_GAIN, P_EQ1_RES, P_EQ1_MIX,
    P_EQ2_MODE, P_EQ2_FRQ, P_EQ2_GAIN, P_EQ2_RES, P_EQ2_MIX,
    P_EQ3_MODE, P_EQ3_FRQ, P_EQ3_GAIN, P_EQ3_RES, P_EQ3_MIX,
    P_DRIVE,
    /* VCA envelope (fm1_env.h): AHDSR. Every time segment reaches about
     * 32 s, because a drone arriving over twenty seconds is an ordinary
     * thing to want here. HOLD is what gives a slow swell an audible peak
     * instead of a corner where the attack and decay curves meet. */
    P_ATTACK, P_HOLD, P_DECAY, P_SUSTAIN, P_RELEASE,
    P_LEVEL, P_PAN,
    /* Collapse this voice to centre regardless of PAN. A mono-compatibility
     * check you can hit while the DAW is recording -- and what the unison and
     * Haas work will need once a voice can be genuinely stereo. */
    P_MONO,
    /* Where this voice's output goes. FOUR cables, each a destination and a
     * gain, so a voice can be sent to a reverb and to the mix at the same
     * time -- parallel patching, which one cable could not express at all.
     * DEST = OFF is how a cable is unplugged, so there is no separate
     * "active" switch to disagree with it.
     *
     * The first one keeps the name P_DEST: it is still the primary cable,
     * and every caller that only ever wanted one keeps working unchanged. */
    P_DEST,       P_OUT1_GAIN,
    P_OUT2_DEST,  P_OUT2_GAIN,
    P_OUT3_DEST,  P_OUT3_GAIN,
    P_OUT4_DEST,  P_OUT4_GAIN,
    /* The modulation matrix: nine destinations, each a DEPTH and a SOURCE.
     *
     * Nine rather than twelve because folding the comb into the filter did
     * it -- COMB TUNE / FB / MIX were three destinations of their own and
     * are now the filter's CUT, RES and MIX, which had to be modulatable
     * anyway. The routing IS the page: four destinations per page with their
     * depth and source visible together, rather than a matrix to navigate.
     *
     * DEPTH is bipolar with 64 as none, so a destination with no source and
     * a destination at zero depth are the same silence reached two ways. */
    P_MD0_DEPTH, P_MD0_SRC,     /* pitch   */
    P_MD1_DEPTH, P_MD1_SRC,     /* timbre  */
    P_MD2_DEPTH, P_MD2_SRC,     /* colour  */
    P_MD3_DEPTH, P_MD3_SRC,     /* level   */
    P_MD4_DEPTH, P_MD4_SRC,     /* F1 cut   */
    P_MD5_DEPTH, P_MD5_SRC,     /* F2 cut   */
    P_MD6_DEPTH, P_MD6_SRC,     /* slot 1 P1 */
    P_MD7_DEPTH, P_MD7_SRC,     /* slot 2 P1 */
    P_MD8_DEPTH, P_MD8_SRC,     /* pan     */

    /* Appended rather than slotted in beside the filters where they belong
     * logically, because every index below is mirrored as a literal in
     * fm1_drone_c.h and inserting would renumber thirty of them for a
     * tidiness nobody can see. The pages decide the order on screen. */

    /* SLOPE, one per filter: 6, 12 or 24 dB per octave. The fourth knob
     * these pages never had.
     *
     * Chosen over KEYTRACK, which was the first answer and the worse one: on
     * an instrument whose notes are LATCHED you set a pitch and leave it, so
     * a cutoff that follows the note earns very little -- while the step from
     * a gentle tilt to a wall is most of what a filter is for. */
    P_F1_POLE, P_F2_POLE,

    /* Two insert slots per voice, between the filters (fm1_slot.h). This is
     * where the comb and the resonator went when they stopped being filter
     * modes -- they can be stacked now, and driven into each other. */
    P_SL1_TYPE, P_SL1_P1, P_SL1_P2, P_SL1_MIX,
    P_SL2_TYPE, P_SL2_P1, P_SL2_P2, P_SL2_MIX,

    /* Appended, not slotted in beside the other envelope controls, for the
     * reason given above: FD_P_LEVEL is the literal 38 in fm1_drone_c.h and
     * thirty indices below it are literals too. Inserting this one where it
     * reads best would silently renumber all of them, and the patch format
     * and CC map with them. The HOLD page puts it next to its family on
     * screen, which is where it actually matters. */
    P_ENV_MODE,
    NPARAM
};

/* Output cable n (0..3), control j. Same shape as P_EQ() and G_FX(). */
#define P_OUT_BASE   P_DEST
#define P_OUT_STRIDE 2
#define P_OUT(n, j)  (P_OUT_BASE + (n) * P_OUT_STRIDE + (j))
#define P_OUT_DEST   0
#define P_OUT_GAIN   1
#define FM1_NODE_OUTS 4

/* Slot n (0..1), control j. Same shape as P_EQ() and G_FX(). */
#define P_SL_BASE    P_SL1_TYPE
#define P_SL_STRIDE  4
#define P_SL(n, j)   (P_SL_BASE + (n) * P_SL_STRIDE + (j))
#define P_SL_TYPE    0
#define P_SL_P1      1
#define P_SL_P2      2
#define P_SL_MIX     3
#define FM1_SLOTS    2

/* Destination n (0-based), control j. Same shape as P_EQ() and G_FX(). */
#define P_MD_BASE    P_MD0_DEPTH
#define P_MD_STRIDE  2
#define P_MD(n, j)   (P_MD_BASE + (n) * P_MD_STRIDE + (j))
#define P_MD_DEPTH   0
#define P_MD_SRC     1

/* What each destination reaches. The order is the order the MOD pages walk
 * them, so a page is a contiguous run of four. */
/* The two filter RESONANCE destinations became the two SLOT destinations
 * when the comb and the resonator moved out of the filter. They had to: the
 * thing worth modulating on a comb is its TUNE, and after the move that
 * parameter was no longer reachable from the matrix at all -- which would
 * have silently broken the one scenario Phase 2 was declared done on, a slow
 * LFO sweeping a comb. Resonance is a character setting you place once;
 * tune is the one that wants to move. */
enum {
    MD_PITCH = 0, MD_TIMBRE, MD_COLOR, MD_LEVEL,
    MD_F1CUT, MD_F2CUT, MD_SL1, MD_SL2,
    MD_PAN,
    MD_NDEST
};

/* A source is none, one of the four LFOs, or the voice's own DRIFT.
 *
 * Drift is in the list because it was already a modulator with nowhere to
 * go: a per-voice random walk (fm1_drift.h) hardwired to exactly two
 * destinations, pitch and timbre, through the FM and MOD attenuverters that
 * Braids' own panel gives it. Those stay -- they are the module's layout --
 * but there was no reason the same signal could not also reach a filter or a
 * pan, which is all this does.
 *
 * It differs from an LFO in the way that matters: every voice has its OWN
 * drift, seeded differently, so routing drift to four voices gives four
 * unrelated movements where routing an LFO gives one shared movement. */
/* ENV is the one UNIPOLAR source. An LFO and a drift both swing either side
 * of zero, so their centre detent is "no modulation"; the envelope only ever
 * rises from silence, so a positive depth opens a filter as the voice swells
 * and a negative one closes it. That asymmetry is the point -- it is what
 * makes a filter track the amplitude contour, which is the single most
 * ordinary patch in subtractive synthesis and was unreachable here.
 *
 * The destinations were never the gap: MD_F1CUT and MD_F2CUT have existed
 * since the matrix was written and already work from any LFO. Only the
 * source was missing. */
#define MD_SRC_NONE  0
#define MD_SRC_LFO1  1
#define MD_SRC_DRIFT 5
#define MD_SRC_ENV   6
/* The four modulation envelopes. ENV above is the voice's own VCA contour,
 * which is a different thing: it is whatever the amplitude is doing, and
 * you cannot change it without changing how loud the voice is. These four
 * are free to be shapes. */
#define MD_SRC_EN1   7
#define MD_SRC_COUNT 11
static const char *const FM1_MODSRC_NAME[MD_SRC_COUNT] = {
    "---", "LFO1", "LFO2", "LFO3", "LFO4", "DRIFT", "VCA",
    "EN1", "EN2", "EN3", "EN4"
};

/* EQ band b (0..2), control j. Same shape as the patchbay's G_FX(). */
/* Modulation envelope n (0..3), control j. */
#define G_EN_BASE    G_EN1_ATK
#define G_EN_STRIDE  9
#define G_EN(n, j)   (G_EN_BASE + (n) * G_EN_STRIDE + (j))
#define G_EN_ATK     0
#define G_EN_HOLD    1
#define G_EN_DEC     2
#define G_EN_SUS     3
#define G_EN_REL     4
#define G_EN_ACRV    5
#define G_EN_RCRV    6
#define G_EN_TRIG    7
#define G_EN_LOOP    8
#define FM1_MOD_ENVS 4

/* What starts one. FREE runs on its own; the rest follow a voice's gate, so
 * an envelope can shadow the voice it is shaping without being wired to it. */
/* One entry per voice, so this list shortened with FM1_VOICES. A trigger
 * aimed at a voice that no longer exists is a control that silently never
 * fires, which is why the K_ENTRIG maxima below move with it. */
enum { ENT_FREE = 0, ENT_V1, ENT_V2, ENT_V3, ENT_NTRIG };
static const char *const FM1_ENTRIG_NAME[ENT_NTRIG] = {
    "FREE", "V1", "V2", "V3"
};

/* Mix bus n (0..3), control j. Same shape as G_FX() and P_EQ(). */
#define G_MIX_BASE   G_MIX1_LEVEL
#define G_MIX_STRIDE 2
#define G_MIX(n, j)  (G_MIX_BASE + (n) * G_MIX_STRIDE + (j))
#define G_MIX_LEVEL  0
#define G_MIX_PAN    1

#define P_EQ_BASE    P_EQ1_MODE
#define P_EQ_STRIDE  5
#define P_EQ(b, j)   (P_EQ_BASE + (b) * P_EQ_STRIDE + (j))
#define P_EQ_MODE    0
#define P_EQ_FRQ     1
#define P_EQ_GAIN    2
#define P_EQ_RES     3
#define P_EQ_MIX     4

/* --- global parameters (MIDI channel 16) -------------------------------- */
enum {
    G_MASTER, G_SPREAD, G_HAAS,
    /* The FX patchbay: four effect channels (fm1_rack.h). Five controls
     * each -- TYPE, two effect parameters, MIX, and DEST, the one cable out.
     * DEST is what makes this a patchbay rather than an insert rack: set it
     * to OFF and everything feeding that channel goes silent, because the
     * cable is unplugged. */
    G_FX1_TYPE, G_FX1_P1, G_FX1_P2, G_FX1_MIX,
    G_FX1_DEST, G_FX1_O1GAIN, G_FX1_O2DEST, G_FX1_O2GAIN,
    G_FX1_O3DEST, G_FX1_O3GAIN, G_FX1_O4DEST, G_FX1_O4GAIN,
    G_FX2_TYPE, G_FX2_P1, G_FX2_P2, G_FX2_MIX,
    G_FX2_DEST, G_FX2_O1GAIN, G_FX2_O2DEST, G_FX2_O2GAIN,
    G_FX2_O3DEST, G_FX2_O3GAIN, G_FX2_O4DEST, G_FX2_O4GAIN,
    G_FX3_TYPE, G_FX3_P1, G_FX3_P2, G_FX3_MIX,
    G_FX3_DEST, G_FX3_O1GAIN, G_FX3_O2DEST, G_FX3_O2GAIN,
    G_FX3_O3DEST, G_FX3_O3GAIN, G_FX3_O4DEST, G_FX3_O4GAIN,
    G_FX4_TYPE, G_FX4_P1, G_FX4_P2, G_FX4_MIX,
    G_FX4_DEST, G_FX4_O1GAIN, G_FX4_O2DEST, G_FX4_O2GAIN,
    G_FX4_O3DEST, G_FX4_O3GAIN, G_FX4_O4DEST, G_FX4_O4GAIN,
    /* Four LFOs, four controls each -- exactly one Page. Global rather than
     * per-voice on purpose: per-voice independence is already what the drift
     * gives, and what these add is the opposite, all four voices moving
     * together (fm1_lfo.h). */
    G_LFO1_RATE, G_LFO1_AMT, G_LFO1_PHASE, G_LFO1_MODE,
    G_LFO1_JIT,  G_LFO1_ENG,  G_LFO1_TRIG,  G_LFO1_POL,
    G_LFO2_RATE, G_LFO2_AMT, G_LFO2_PHASE, G_LFO2_MODE,
    G_LFO2_JIT,  G_LFO2_ENG,  G_LFO2_TRIG,  G_LFO2_POL,
    G_LFO3_RATE, G_LFO3_AMT, G_LFO3_PHASE, G_LFO3_MODE,
    G_LFO3_JIT,  G_LFO3_ENG,  G_LFO3_TRIG,  G_LFO3_POL,
    G_LFO4_RATE, G_LFO4_AMT, G_LFO4_PHASE, G_LFO4_MODE,
    G_LFO4_JIT,  G_LFO4_ENG,  G_LFO4_TRIG,  G_LFO4_POL,
    /* The four mix buses. Each sums whatever points at it, applies a level
     * and a pan, and goes to the main output -- there is no DEST here on
     * purpose (fm1_route.h). Appended rather than placed beside the
     * patchbay, because fm1_drone_c.h mirrors the FX and LFO indices as
     * literals and inserting would renumber all of them. */
    /* FOUR MODULATION ENVELOPES, global.
     *
     * The per-voice envelope is the VCA and cannot be anything else -- every
     * voice needs its own amplitude contour. These are separate, and exist
     * because a modulation matrix whose only non-LFO source is an amplitude
     * envelope is a matrix with one interesting row: you could not open a
     * filter without also shaping the level, because it was the same
     * envelope.
     *
     * A TRIGGER rather than a gate: each one follows a chosen voice's gate,
     * or free-runs. LOOP restarts it when it finishes, which is what turns
     * an envelope into a shape generator.
     *
     * No MODE here. The VCA envelope's mode is about the GATE and takes a
     * shape with it; these have a trigger instead, so they need only the
     * curves. */
    G_EN1_ATK, G_EN1_HOLD, G_EN1_DEC, G_EN1_SUS, G_EN1_REL,
    G_EN1_ACRV, G_EN1_RCRV, G_EN1_TRIG, G_EN1_LOOP,
    G_EN2_ATK, G_EN2_HOLD, G_EN2_DEC, G_EN2_SUS, G_EN2_REL,
    G_EN2_ACRV, G_EN2_RCRV, G_EN2_TRIG, G_EN2_LOOP,
    G_EN3_ATK, G_EN3_HOLD, G_EN3_DEC, G_EN3_SUS, G_EN3_REL,
    G_EN3_ACRV, G_EN3_RCRV, G_EN3_TRIG, G_EN3_LOOP,
    G_EN4_ATK, G_EN4_HOLD, G_EN4_DEC, G_EN4_SUS, G_EN4_REL,
    G_EN4_ACRV, G_EN4_RCRV, G_EN4_TRIG, G_EN4_LOOP,

    G_MIX1_LEVEL, G_MIX1_PAN,
    G_MIX2_LEVEL, G_MIX2_PAN,
    G_MIX3_LEVEL, G_MIX3_PAN,
    G_MIX4_LEVEL, G_MIX4_PAN,
    NGPARAM
};

/* LFO n (0-based), control j. Same shape as G_FX(). */
#define G_LFO_BASE   G_LFO1_RATE
#define G_LFO_STRIDE 8
#define G_LFO(n, j)  (G_LFO_BASE + (n) * G_LFO_STRIDE + (j))
#define G_LFO_RATE   0
#define G_LFO_AMT    1
#define G_LFO_PHASE  2
#define G_LFO_MODE   3      /* the WAVE: triangle, saw, square, S&H ... */
#define G_LFO_JIT    4      /* how much the period wanders, cycle to cycle */
#define G_LFO_ENG    5      /* how far the random modes jump */
#define G_LFO_TRIG   6      /* FREE, or restart with a voice */
#define G_LFO_POL    7      /* LFP_* -- which half of the swing comes out */

/* POLARITY belongs to the SOURCE, not to the route. A negative depth in the
 * matrix already inverts a route, so an invert switch here as well would be
 * two controls that multiply -- and -1 x -1 = +1 is a bug report waiting to
 * be filed. What is NOT reachable from the matrix is RANGE: an LFO swinging
 * +-1 and one swinging 0..+1 are different signals, not the same signal
 * routed differently, and every destination should see the same one. */
enum { LFP_BI = 0, LFP_POS, LFP_NEG, LFP_NPOL };
static const char *const FM1_LFOPOL_NAME[LFP_NPOL] = { "BI", "POS", "NEG" };

/* Channel n (0-based) parameter j. The five-per-channel stride is relied on
 * by the engine's SetGlobal and by any UI that walks the patchbay. */
#define G_FX_BASE    G_FX1_TYPE
#define G_FX_STRIDE  12
#define G_FX(n, j)   (G_FX_BASE + (n) * G_FX_STRIDE + (j))
#define G_FX_TYPE    0
#define G_FX_P1      1
#define G_FX_P2      2
#define G_FX_MIX     3
#define G_FX_DEST    4
/* Cable c (0..3) of effect channel n: DEST then GAIN, four times, starting
 * where the single DEST used to be. An effect fans out exactly the way a
 * voice does -- same four cables, same `---` for unplugged -- which is the
 * point of having one routing model instead of two. */
#define G_FX_OUT(n, c, j) (G_FX(n, G_FX_DEST) + (c) * 2 + (j))

/* --- mixer meter ladder ---------------------------------------------------
 *
 * Nine segments, lit from the bottom when Meter() reaches each threshold.
 * The engine ignores this; the firmware's UI draws it.
 *
 * Spacing is roughly logarithmic -- 6 dB per step up to -12, then 3 dB -- so
 * the useful top of the range gets the resolution. A linear ladder puts seven
 * of the nine segments below -18 dB, where nothing worth seeing happens.
 *
 *   segment   1   2   3   4   5    6    7    8    9
 *   dBFS    -36 -30 -24 -18 -12   -9   -6   -3    0
 *   colour  <------- green ------> <----- blue ----->
 *
 * All nine turn RED while Clipping() holds, rather than only the top one: an
 * overload should be readable from across a room, not found by inspecting the
 * last segment.
 */
#define FM1_METER_SEGS   9
#define FM1_METER_GREEN  5      /* segments 1..5 green, 6..9 blue */

static const uint8_t FM1_METER_STEPS[FM1_METER_SEGS] = {
    2, 4, 8, 16, 32, 45, 64, 90, 127
};

/* How a value is shown. The engine ignores this; the firmware's UI uses it. */
enum {
    K_NUM,      /* 0..max as a number */
    K_BIP,      /* bipolar around the centre */
    K_ONOFF,
    K_SHAPE,    /* a Braids shape name */
    K_PCT,
    K_CENTS,    /* cents, one per step, centre at def */
    K_OCT,      /* octave offset, shown signed around the centre */
    K_HZ,       /* a filter corner: the knob is a MIDI note, shown in Hz */
    K_MS,       /* an envelope segment, shown as a time */
    K_RATE,     /* an LFO rate, shown in Hz or as a cycle length */
    K_RATIO,
    K_FTYPE,    /* a filter mode name, FM1_FMODE_NAME in fm1_filter.h */
    K_FXTYPE,   /* an effect name,     FM1_FXNAME   in fm1_rack.h */
    K_DEST,     /* a routing target,  FM1_DESTNAME in fm1_rack.h */
    K_EQMODE,   /* an EQ band mode, FM1_EQ_MODE_NAME in fm1_eq.h */
    K_LFOMODE,  /* an LFO shape, FM1_LFO_MODE_NAME in fm1_lfo.h */
    K_MODSRC,   /* a modulation source, FM1_MODSRC_NAME above */
    K_SLOT,     /* an insert slot type, FM1_SLOT_NAME in fm1_slot.h */
    K_POLES,    /* a filter slope, FM1_FPOLE_NAME in fm1_filter.h */
    K_ENVMODE,  /* an envelope mode, FM1_ENVMODE_NAME in fm1_env.h */
    K_ENTRIG,   /* what starts an envelope or an LFO, FM1_ENTRIG_NAME */
    K_LFOPOL,   /* an LFO's polarity, FM1_LFOPOL_NAME */
    K_SRATE,    /* a CRUSH sample rate, fm1_crush_hz in fm1_crush_table.h */
    K_BITS,     /* a CRUSH word length, 2..16 bits */
    K_DMS       /* a DELAY time, fm1_fx_delay_q8 in fm1_route.h */
};

typedef struct {
    const char *name;   /* 8 characters at most: the screen label */
    uint8_t     max;    /* inclusive */
    uint8_t     def;
    uint8_t     kind;
    uint8_t     cc;     /* a fixed CC, or 0 to take the next from CC_AUTO_BASE */
} fm1_pdef_t;

/* Parameters with cc == 0 are assigned CC_AUTO_BASE, +1, +2 ... in table
 * order. Pinned CCs are the General MIDI conventions so a generic controller
 * and Ableton's own mappings do the expected thing. */
#define CC_AUTO_BASE 20

static const fm1_pdef_t FM1_PDEF[NPARAM] = {
    /*               name       max  def  kind      cc */
    [P_SHAPE]      = {"SHAPE",   47,   0, K_SHAPE,   0},
    [P_TIMBRE]     = {"TIMBRE", 127,  64, K_NUM,     0},
    [P_COLOR]      = {"COLOR",  127,  64, K_NUM,     0},
    /* 64 = centre = no modulation, as an attenuverter's detent. FM defaults
     * a little open so the instrument breathes out of the box; MOD defaults
     * closed because on the TRIPLE_*, FM and wavetable shapes TIMBRE is a
     * quantised table and modulating it steps rather than glides. */
    /* 64, the centre. It was 80, which on a BIPOLAR control means the knob
     * comes up reading +16 and its detent is not where it starts -- the same
     * audit that found the comb's missing half flagged this. The boot patch
     * sets FM per voice anyway, so the musical opening position is
     * unaffected; this is only what the parameter means with nothing
     * loaded. */
    [P_FM]         = {"FM",     127,  64, K_BIP,     0},
    [P_MOD]        = {"MOD",    127,  64, K_BIP,     0},
    /* A RATE, shown in hertz, on the LFO's scale -- the two are the same
     * kind of thing and used to disagree about how to say so. The default
     * is ~0.06 Hz: one wander every fifteen seconds or so, which is what
     * makes a drone sound alive rather than detuned. */
    [P_DRIFT_RATE] = {"DRIFT RATE",127,  20, K_RATE,    0},
    /* OCTAVE is an OFFSET, so it is shown as one. As a plain 0..8 the centre
     * read "OCTAVE 004", which says nothing about being centred and makes
     * "down one" look like a move to 3 rather than to -1. */
    [P_OCTAVE]     = {"OCTAVE",   8,   4, K_OCT,     0},
    /* DETUNE counts CENTS, one per click, which is why max is 100 and not
     * 127. It used to be 0..127 displayed as -64..+63 and called cents while
     * the engine gave it +-50 -- so the number was 28% larger than the
     * detuning, and a click was 0.78 of the unit printed on the screen. */
    [P_DETUNE]     = {"DETUNE", 100,  50, K_CENTS,   0},
    [P_GLIDE]      = {"GLIDE",  127,   0, K_NUM,     0},
    /* Both filters default to OFF, which is a true bypass. A patch that wants
     * the old comb character sets F1 TYPE to COMB explicitly -- the previous
     * default was a comb at mix 0, which was the same silence reached by a
     * more expensive route. CUT is centred because its meaning is per mode:
     * absolute cutoff for LP/BP/HP, a semitone offset for RESO, a delay ratio
     * for COMB, and 64 is the neutral reading of all three. */
    /* max is F_NMODES-1 and def is F_OFF, written as literals so this header
     * stays free of fm1_filter.h -- which would drag braids::Svf in and make
     * it C++ only. fm1_drone.cc static_asserts that they still agree. */
    [P_F1_TYPE]    = {"F1 TYPE",  4,   0, K_FTYPE,   0},
    [P_F1_CUT]     = {"F1 CUT", 127,  64, K_HZ,      74},  /* GM brightness */
    [P_F1_RES]     = {"F1 RES", 127,   0, K_NUM,     71},  /* GM harmonic content */
    [P_F1_MIX]     = {"F1 MIX", 127, 127, K_PCT,     0},
    [P_F2_TYPE]    = {"F2 TYPE",  4,   0, K_FTYPE,   0},
    [P_F2_CUT]     = {"F2 CUT", 127,  64, K_HZ,      0},
    [P_F2_RES]     = {"F2 RES", 127,   0, K_NUM,     0},
    [P_F2_MIX]     = {"F2 MIX", 127, 127, K_PCT,     0},
    /* Three EQ bands. GAIN is centred (flat); MODE 0 is shelf/peak and 1 is
     * the pass or notch. Defaults put the bands at roughly 65 Hz, 523 Hz and
     * 2 kHz -- low, mid, air -- so the page is useful before anything is
     * moved. */
    [P_EQ1_MODE]  = {"EQ1 MODE",  1,   0, K_EQMODE,  0},
    [P_EQ1_FRQ]   = {"EQ1 FREQ",127,  36, K_HZ,      0},
    [P_EQ1_GAIN]  = {"EQ1 GAIN",127,  64, K_BIP,     0},
    [P_EQ1_RES]   = {"EQ1 RES",127,  40, K_NUM,     0},
    [P_EQ1_MIX]   = {"EQ1 MIX",127, 127, K_PCT,     0},
    [P_EQ2_MODE]  = {"EQ2 MODE",  1,   0, K_EQMODE,  0},
    [P_EQ2_FRQ]   = {"EQ2 FREQ",127,  72, K_HZ,      0},
    [P_EQ2_GAIN]  = {"EQ2 GAIN",127,  64, K_BIP,     0},
    [P_EQ2_RES]   = {"EQ2 RES",127,  40, K_NUM,     0},
    [P_EQ2_MIX]   = {"EQ2 MIX",127, 127, K_PCT,     0},
    [P_EQ3_MODE]  = {"EQ3 MODE",  1,   0, K_EQMODE,  0},
    [P_EQ3_FRQ]   = {"EQ3 FREQ",127,  96, K_HZ,      0},
    [P_EQ3_GAIN]  = {"EQ3 GAIN",127,  64, K_BIP,     0},
    [P_EQ3_RES]   = {"EQ3 RES",127,  40, K_NUM,     0},
    [P_EQ3_MIX]   = {"EQ3 MIX",127, 127, K_PCT,     0},
    [P_DRIVE]      = {"DRIVE",  127,   0, K_NUM,     0},
    /* Defaults are an organ: quick attack, no hold, full sustain, short
     * release. An instrument you switch on should make a sound when you
     * press a key, not fade in politely -- and SUSTAIN at full means DECAY
     * does nothing until you ask it to, so the envelope starts out of the
     * way. */
    [P_ATTACK]     = {"ATTACK", 127,   8, K_MS,      0},
    [P_HOLD]       = {"HOLD",   127,   0, K_MS,      0},
    [P_DECAY]      = {"DECAY",  127,  40, K_MS,      0},
    [P_SUSTAIN]    = {"SUSTAIN",127, 127, K_NUM,     0},
    [P_RELEASE]    = {"RELEASE",127,  20, K_MS,      0},
    [P_LEVEL]      = {"LEVEL",  127, 100, K_NUM,     7},   /* GM volume */
    [P_PAN]        = {"PAN",    127,  64, K_BIP,    10},   /* GM pan */
    [P_MONO]       = {"MONO",     1,   0, K_ONOFF,   0},
    /* Defaults straight to OUT: a new voice is audible. Having to patch a
     * cable before anything is heard is correct for a modular and wrong for
     * an instrument you just switched on. max is DEST_NDEST-1 as a literal,
     * checked against the enum in fm1_drone.cc. */
    /* The knob row shows the LAST WORD of a name (fm1_label_fit), so these
     * read as TO and SEND beside the voice's own LEVEL and PAN. They were
     * OUTn LVL, which abbreviated to "LVL" and sat next to "LEVEL" meaning
     * something else entirely -- how much goes down this cable, against how
     * loud the voice is. A send is an amount; the voice has the level. */
    [P_DEST]       = {"OUT1 TO",  9,   9, K_DEST,    0},
    [P_OUT1_GAIN]  = {"OUT1 SEND",127, 127, K_PCT,     0},
    /* The other three start unplugged: a voice that suddenly came out of
     * four places on boot would be a surprise, not a feature. */
    [P_OUT2_DEST]  = {"OUT2 TO",  9,   0, K_DEST,    0},
    [P_OUT2_GAIN]  = {"OUT2 SEND",127, 127, K_PCT,     0},
    [P_OUT3_DEST]  = {"OUT3 TO",  9,   0, K_DEST,    0},
    [P_OUT3_GAIN]  = {"OUT3 SEND",127, 127, K_PCT,     0},
    [P_OUT4_DEST]  = {"OUT4 TO",  9,   0, K_DEST,    0},
    [P_OUT4_GAIN]  = {"OUT4 SEND",127, 127, K_PCT,     0},

    /* Everything off: a new patch modulates nothing until asked. DEPTH is
     * bipolar so 64 is the centre detent, exactly as FM and MOD are on the
     * BRAIDS page -- the same gesture means the same thing. */
    [P_MD0_DEPTH] = {"PITCH",  127,  64, K_BIP,     0},
    [P_MD0_SRC]   = {"PITCH SRC",   5,   0, K_MODSRC,  0},
    [P_MD1_DEPTH] = {"TIMBRE", 127,  64, K_BIP,     0},
    [P_MD1_SRC]   = {"TIMBRE SRC",   5,   0, K_MODSRC,  0},
    [P_MD2_DEPTH] = {"COLOR",  127,  64, K_BIP,     0},
    [P_MD2_SRC]   = {"COLOR SRC",   5,   0, K_MODSRC,  0},
    [P_MD3_DEPTH] = {"LEVEL",  127,  64, K_BIP,     0},
    [P_MD3_SRC]   = {"LEVEL SRC",   5,   0, K_MODSRC,  0},
    [P_MD4_DEPTH] = {"F1CUT",  127,  64, K_BIP,     0},
    [P_MD4_SRC]   = {"F1CUT SRC",   5,   0, K_MODSRC,  0},
    [P_MD5_DEPTH] = {"F2CUT",  127,  64, K_BIP,     0},
    [P_MD5_SRC]   = {"F2CUT SRC",   5,   0, K_MODSRC,  0},
    [P_MD6_DEPTH] = {"SLOT1",  127,  64, K_BIP,     0},
    [P_MD6_SRC]   = {"SLOT1 SRC",   5,   0, K_MODSRC,  0},
    [P_MD7_DEPTH] = {"SLOT2",  127,  64, K_BIP,     0},
    [P_MD7_SRC]   = {"SLOT2 SRC",   5,   0, K_MODSRC,  0},
    [P_MD8_DEPTH] = {"PAN",    127,  64, K_BIP,     0},
    [P_MD8_SRC]   = {"PAN SRC",   5,   0, K_MODSRC,  0},

    /* 12 dB is the default because it is what the filter was before the
     * knob existed -- no patch changes character by gaining a control. */
    [P_F1_POLE]    = {"F1 SLOPE",   2,   1, K_POLES,   0},
    [P_F2_POLE]    = {"F2 SLOPE",   2,   1, K_POLES,   0},

    /* Both slots start OFF, which is a true bypass rather than a wet/dry at
     * zero -- the same silence, reached without the arithmetic. P1 centres
     * because it is a tune or an offset on half the types. */
    [P_SL1_TYPE]   = {"SL1 TYPE",  4,   0, K_SLOT,    0},
    [P_SL1_P1]     = {"SL1 P1", 127,  64, K_NUM,     0},
    [P_SL1_P2]     = {"SL1 P2", 127,  64, K_NUM,     0},
    [P_SL1_MIX]    = {"SL1 MIX",127, 127, K_PCT,     0},
    [P_SL2_TYPE]   = {"SL2 TYPE",  4,   0, K_SLOT,    0},
    [P_SL2_P1]     = {"SL2 P1", 127,  64, K_NUM,     0},
    [P_SL2_P2]     = {"SL2 P2", 127,  64, K_NUM,     0},
    [P_SL2_MIX]    = {"SL2 MIX",127, 127, K_PCT,     0},

    /* Last, because P_ENV_MODE is last in the enum and C++ requires
     * designated initialisers in declaration order -- putting this row
     * beside its family read better and would not compile. DRONE is the
     * default: a note latches and MUTE is what reaches RELEASE, which is the
     * instrument this is. ANALOG and DIGITAL hand the key release back. */
    [P_ENV_MODE]   = {"ENV MODE", 2,   0, K_ENVMODE, 0},
};

static const fm1_pdef_t FM1_GDEF[NGPARAM] = {
    [G_MASTER]     = {"MASTER", 127, 100, K_NUM,     7},
    [G_SPREAD]     = {"SPREAD", 127,   0, K_NUM,     0},
    /* Bipolar: 64 is no delay, and either side can be the early one. A
     * one-directional widener always pushes the image the same way, so
     * using it on two voices stacks them in the same place instead of
     * opening them apart. */
    [G_HAAS]       = {"HAAS",   127,  64, K_BIP,     0},

    /* Effect channels. max for TYPE is FX_NTYPES-1 and for OUT is
     * DEST_NDEST-1, written as literals so this header stays free of
     * fm1_rack.h; fm1_drone.cc static_asserts both. Every channel starts
     * unplugged (DEST OFF), so a patch opts into the FX rather than having
     * to switch them off. */
    [G_FX1_TYPE]   = {"FX1 TYPE", 10,   0, K_FXTYPE,  0},
    [G_FX1_P1]     = {"FX1 P1", 127,  64, K_NUM,     0},
    [G_FX1_P2]     = {"FX1 P2", 127,  64, K_NUM,     0},
    [G_FX1_MIX]    = {"FX1 MIX",127, 127, K_PCT,     0},
    [G_FX1_DEST]   = {"FX1 O1 TO",  9,   0, K_DEST,    0},
    [G_FX1_O1GAIN] = {"FX1 O1 SEND",127, 127, K_PCT,     0},
    [G_FX1_O2DEST] = {"FX1 O2 TO",  9,   0, K_DEST,    0},
    [G_FX1_O2GAIN] = {"FX1 O2 SEND",127, 127, K_PCT,     0},
    [G_FX1_O3DEST] = {"FX1 O3 TO",  9,   0, K_DEST,    0},
    [G_FX1_O3GAIN] = {"FX1 O3 SEND",127, 127, K_PCT,     0},
    [G_FX1_O4DEST] = {"FX1 O4 TO",  9,   0, K_DEST,    0},
    [G_FX1_O4GAIN] = {"FX1 O4 SEND",127, 127, K_PCT,     0},
    [G_FX2_TYPE]   = {"FX2 TYPE", 10,   0, K_FXTYPE,  0},
    [G_FX2_P1]     = {"FX2 P1", 127,  64, K_NUM,     0},
    [G_FX2_P2]     = {"FX2 P2", 127,  64, K_NUM,     0},
    [G_FX2_MIX]    = {"FX2 MIX",127, 127, K_PCT,     0},
    [G_FX2_DEST]   = {"FX2 O1 TO",  9,   0, K_DEST,    0},
    [G_FX2_O1GAIN] = {"FX2 O1 SEND",127, 127, K_PCT,     0},
    [G_FX2_O2DEST] = {"FX2 O2 TO",  9,   0, K_DEST,    0},
    [G_FX2_O2GAIN] = {"FX2 O2 SEND",127, 127, K_PCT,     0},
    [G_FX2_O3DEST] = {"FX2 O3 TO",  9,   0, K_DEST,    0},
    [G_FX2_O3GAIN] = {"FX2 O3 SEND",127, 127, K_PCT,     0},
    [G_FX2_O4DEST] = {"FX2 O4 TO",  9,   0, K_DEST,    0},
    [G_FX2_O4GAIN] = {"FX2 O4 SEND",127, 127, K_PCT,     0},
    [G_FX3_TYPE]   = {"FX3 TYPE", 10,   0, K_FXTYPE,  0},
    [G_FX3_P1]     = {"FX3 P1", 127,  64, K_NUM,     0},
    [G_FX3_P2]     = {"FX3 P2", 127,  64, K_NUM,     0},
    [G_FX3_MIX]    = {"FX3 MIX",127, 127, K_PCT,     0},
    [G_FX3_DEST]   = {"FX3 O1 TO",  9,   0, K_DEST,    0},
    [G_FX3_O1GAIN] = {"FX3 O1 SEND",127, 127, K_PCT,     0},
    [G_FX3_O2DEST] = {"FX3 O2 TO",  9,   0, K_DEST,    0},
    [G_FX3_O2GAIN] = {"FX3 O2 SEND",127, 127, K_PCT,     0},
    [G_FX3_O3DEST] = {"FX3 O3 TO",  9,   0, K_DEST,    0},
    [G_FX3_O3GAIN] = {"FX3 O3 SEND",127, 127, K_PCT,     0},
    [G_FX3_O4DEST] = {"FX3 O4 TO",  9,   0, K_DEST,    0},
    [G_FX3_O4GAIN] = {"FX3 O4 SEND",127, 127, K_PCT,     0},
    [G_FX4_TYPE]   = {"FX4 TYPE", 10,   0, K_FXTYPE,  0},
    [G_FX4_P1]     = {"FX4 P1", 127,  64, K_NUM,     0},
    [G_FX4_P2]     = {"FX4 P2", 127,  64, K_NUM,     0},
    [G_FX4_MIX]    = {"FX4 MIX",127, 127, K_PCT,     0},
    [G_FX4_DEST]   = {"FX4 O1 TO",  9,   0, K_DEST,    0},
    [G_FX4_O1GAIN] = {"FX4 O1 SEND",127, 127, K_PCT,     0},
    [G_FX4_O2DEST] = {"FX4 O2 TO",  9,   0, K_DEST,    0},
    [G_FX4_O2GAIN] = {"FX4 O2 SEND",127, 127, K_PCT,     0},
    [G_FX4_O3DEST] = {"FX4 O3 TO",  9,   0, K_DEST,    0},
    [G_FX4_O3GAIN] = {"FX4 O3 SEND",127, 127, K_PCT,     0},
    [G_FX4_O4DEST] = {"FX4 O4 TO",  9,   0, K_DEST,    0},
    [G_FX4_O4GAIN] = {"FX4 O4 SEND",127, 127, K_PCT,     0},

    /* AMOUNT defaults to 0: an LFO that is running but reaching nothing is
     * the right state to switch on in. RATE defaults slow -- 24 of 127 on an
     * exponential 0.01..20 Hz scale is 0.042 Hz, a 23.8 second cycle, which
     * is what this instrument is for.
     *
     * That line used to say "about 0.1 Hz, a ten-second cycle". It was wrong
     * by a factor of two and nobody could tell, because the screen showed
     * `024`. The first thing the new readout did was contradict it -- which
     * is the argument for units in one sentence. PHASE spreads the four apart so
     * that two of them assigned to the same destination do not simply sum
     * into one deeper modulation. */
    [G_LFO1_RATE]  = {"LFO1 RATE",127,  24, K_RATE,    0},
    [G_LFO1_AMT]   = {"LFO1 AMOUNT",127,   0, K_NUM,     0},
    [G_LFO1_PHASE] = {"LFO1 PHASE",127,   0, K_NUM,     0},
    [G_LFO1_MODE]  = {"LFO1 MODE",  6,   0, K_LFOMODE, 0},
    [G_LFO1_JIT]   = {"LFO1 JITTER",127,  0, K_PCT,     0},
    [G_LFO1_ENG]   = {"LFO1 ENERGY",127,127, K_PCT,     0},
    [G_LFO1_TRIG]  = {"LFO1 TRIG",    3,   0, K_ENTRIG,  0},
    [G_LFO1_POL]   = {"LFO1 POL",     2,   0, K_LFOPOL,  0},
    [G_LFO2_RATE]  = {"LFO2 RATE",127,  30, K_RATE,    0},
    [G_LFO2_AMT]   = {"LFO2 AMOUNT",127,   0, K_NUM,     0},
    [G_LFO2_PHASE] = {"LFO2 PHASE",127,  32, K_NUM,     0},
    [G_LFO2_MODE]  = {"LFO2 MODE",  6,   0, K_LFOMODE, 0},
    [G_LFO2_JIT]   = {"LFO2 JITTER",127,  0, K_PCT,     0},
    [G_LFO2_ENG]   = {"LFO2 ENERGY",127,127, K_PCT,     0},
    [G_LFO2_TRIG]  = {"LFO2 TRIG",    3,   0, K_ENTRIG,  0},
    [G_LFO2_POL]   = {"LFO2 POL",     2,   0, K_LFOPOL,  0},
    [G_LFO3_RATE]  = {"LFO3 RATE",127,  18, K_RATE,    0},
    [G_LFO3_AMT]   = {"LFO3 AMOUNT",127,   0, K_NUM,     0},
    [G_LFO3_PHASE] = {"LFO3 PHASE",127,  64, K_NUM,     0},
    [G_LFO3_MODE]  = {"LFO3 MODE",  6,   6, K_LFOMODE, 0},   /* SMOOTH */
    [G_LFO3_JIT]   = {"LFO3 JITTER",127,  0, K_PCT,     0},
    [G_LFO3_ENG]   = {"LFO3 ENERGY",127,127, K_PCT,     0},
    [G_LFO3_TRIG]  = {"LFO3 TRIG",    3,   0, K_ENTRIG,  0},
    [G_LFO3_POL]   = {"LFO3 POL",     2,   0, K_LFOPOL,  0},
    [G_LFO4_RATE]  = {"LFO4 RATE",127,  36, K_RATE,    0},
    [G_LFO4_AMT]   = {"LFO4 AMOUNT",127,   0, K_NUM,     0},
    [G_LFO4_PHASE] = {"LFO4 PHASE",127,  96, K_NUM,     0},
    [G_LFO4_MODE]  = {"LFO4 MODE",  6,   0, K_LFOMODE, 0},
    [G_LFO4_JIT]   = {"LFO4 JITTER",127,  0, K_PCT,     0},
    [G_LFO4_ENG]   = {"LFO4 ENERGY",127,127, K_PCT,     0},
    [G_LFO4_TRIG]  = {"LFO4 TRIG",    3,   0, K_ENTRIG,  0},
    [G_LFO4_POL]   = {"LFO4 POL",     2,   0, K_LFOPOL,  0},

    /* Last, because the mix buses are last in the enum and C++ wants
     * designated initialisers in declaration order. */
    [G_EN1_ATK]  = {"EN1 ATT",127,  8, K_MS,      0},
    [G_EN1_HOLD] = {"EN1 HOLD", 127,   0, K_MS,      0},
    [G_EN1_DEC]  = {"EN1 DEC",127,  40, K_MS,      0},
    [G_EN1_SUS]  = {"EN1 SUS",127,127, K_NUM,    0},
    [G_EN1_REL]  = {"EN1 REL",127, 20, K_MS,     0},
    [G_EN1_ACRV] = {"EN1 ACURV",127,127, K_PCT,    0},
    [G_EN1_RCRV] = {"EN1 RCURV",127,127, K_PCT,    0},
    [G_EN1_TRIG] = {"EN1 TRIG",    3,  0, K_ENTRIG,  0},
    [G_EN1_LOOP] = {"EN1 LOOP",    1,  0, K_ONOFF,   0},
    [G_EN2_ATK]  = {"EN2 ATT",127,  8, K_MS,      0},
    [G_EN2_HOLD] = {"EN2 HOLD", 127,   0, K_MS,      0},
    [G_EN2_DEC]  = {"EN2 DEC",127,  40, K_MS,      0},
    [G_EN2_SUS]  = {"EN2 SUS",127,127, K_NUM,    0},
    [G_EN2_REL]  = {"EN2 REL",127, 20, K_MS,     0},
    [G_EN2_ACRV] = {"EN2 ACURV",127,127, K_PCT,    0},
    [G_EN2_RCRV] = {"EN2 RCURV",127,127, K_PCT,    0},
    [G_EN2_TRIG] = {"EN2 TRIG",    3,  0, K_ENTRIG,  0},
    [G_EN2_LOOP] = {"EN2 LOOP",    1,  0, K_ONOFF,   0},
    [G_EN3_ATK]  = {"EN3 ATT",127,  8, K_MS,      0},
    [G_EN3_HOLD] = {"EN3 HOLD", 127,   0, K_MS,      0},
    [G_EN3_DEC]  = {"EN3 DEC",127,  40, K_MS,      0},
    [G_EN3_SUS]  = {"EN3 SUS",127,127, K_NUM,    0},
    [G_EN3_REL]  = {"EN3 REL",127, 20, K_MS,     0},
    [G_EN3_ACRV] = {"EN3 ACURV",127,127, K_PCT,    0},
    [G_EN3_RCRV] = {"EN3 RCURV",127,127, K_PCT,    0},
    [G_EN3_TRIG] = {"EN3 TRIG",    3,  0, K_ENTRIG,  0},
    [G_EN3_LOOP] = {"EN3 LOOP",    1,  0, K_ONOFF,   0},
    [G_EN4_ATK]  = {"EN4 ATT",127,  8, K_MS,      0},
    [G_EN4_HOLD] = {"EN4 HOLD", 127,   0, K_MS,      0},
    [G_EN4_DEC]  = {"EN4 DEC",127,  40, K_MS,      0},
    [G_EN4_SUS]  = {"EN4 SUS",127,127, K_NUM,    0},
    [G_EN4_REL]  = {"EN4 REL",127, 20, K_MS,     0},
    [G_EN4_ACRV] = {"EN4 ACURV",127,127, K_PCT,    0},
    [G_EN4_RCRV] = {"EN4 RCURV",127,127, K_PCT,    0},
    [G_EN4_TRIG] = {"EN4 TRIG",    3,  0, K_ENTRIG,  0},
    [G_EN4_LOOP] = {"EN4 LOOP",    1,  0, K_ONOFF,   0},
    [G_MIX1_LEVEL] = {"MIX1 LVL",127, 100, K_NUM,     0},
    [G_MIX1_PAN]   = {"MIX1 PAN",127,  64, K_BIP,     0},
    [G_MIX2_LEVEL] = {"MIX2 LVL",127, 100, K_NUM,     0},
    [G_MIX2_PAN]   = {"MIX2 PAN",127,  64, K_BIP,     0},
    [G_MIX3_LEVEL] = {"MIX3 LVL",127, 100, K_NUM,     0},
    [G_MIX3_PAN]   = {"MIX3 PAN",127,  64, K_BIP,     0},
    [G_MIX4_LEVEL] = {"MIX4 LVL",127, 100, K_NUM,     0},
    [G_MIX4_PAN]   = {"MIX4 PAN",127,  64, K_BIP,     0},
};

/* --- which parameters are slewed -----------------------------------------
 *
 * A 7-bit control is 128 steps, and on a sustained drone a step in anything
 * that multiplies the signal is a click. The engine slews those toward their
 * target at block rate instead of jumping (docs/ROADMAP.md, Phase 1).
 *
 * Mostly this follows from `kind`: an enum has nothing between its values, so
 * sliding through them would be meaningless -- a filter easing from COMB to
 * RESO is not a thing. Everything continuous is slewed.
 *
 * The exceptions are real rather than tidy:
 *
 *   OCTAVE       a button, and an octave should land when pressed. Sliding
 *                there is what GLIDE is for, and it is a separate control.
 *   A H D S R    times, not levels. There is nothing to zipper, and slewing
 *                a time means nothing. SUSTAIN is a level but the envelope
 *                already moves toward it at the decay rate -- it is slewed
 *                by construction, and slewing it twice would only add lag.
 *   DRIFT RATE   the drift wanders continuously anyway; a step in its speed
 *                is inaudible because the output is already smooth.
 */
static inline int fm1_param_is_smoothed(uint8_t p)
{
    if (p >= NPARAM) return 0;
    switch (p) {
    case P_OCTAVE: case P_DRIFT_RATE:
    case P_ATTACK: case P_HOLD: case P_DECAY: case P_SUSTAIN: case P_RELEASE:
    case P_ENV_MODE:
        return 0;
    default:
        break;
    }
    switch (FM1_PDEF[p].kind) {
    case K_SHAPE: case K_ONOFF: case K_FTYPE:
    case K_FXTYPE: case K_DEST: case K_EQMODE: case K_MODSRC: case K_SLOT:
    case K_POLES:
        return 0;
    default:
        return 1;
    }
}

static inline int fm1_gparam_is_smoothed(uint8_t p)
{
    if (p >= NGPARAM) return 0;
    /* An LFO's RATE and PHASE move its oscillator, not the audio: slewing
     * them would make the knob feel laggy to no purpose, since the thing
     * they steer is already smooth. AMOUNT does scale a signal, so it is
     * slewed like any other gain. */
    switch (p) {
    case G_LFO1_RATE: case G_LFO1_PHASE:
    case G_LFO2_RATE: case G_LFO2_PHASE:
    case G_LFO3_RATE: case G_LFO3_PHASE:
    case G_LFO4_RATE: case G_LFO4_PHASE:
        return 0;
    default:
        break;
    }
    switch (FM1_GDEF[p].kind) {
    case K_SHAPE: case K_ONOFF: case K_FTYPE:
    case K_FXTYPE: case K_DEST: case K_EQMODE: case K_LFOMODE:
        return 0;
    default:
        return 1;
    }
}

/* How fast. The slew is a one-pole at block rate -- 172 blocks a second --
 * so a shift of 3 closes 1/8 of the remaining gap each block: 63% of the way
 * in 8 blocks, about 46 ms. Fast enough that a knob still feels direct, slow
 * enough that a 128th-of-range step stops being a click.
 *
 * A one-pole never actually ARRIVES, which matters twice over. The gap only
 * shrinks by 7/8 a block, so a full-scale jump needs 62 blocks -- 360 ms --
 * to land exactly, and for the last 36 of those the value is already within
 * one step of its target and audibly finished. Those blocks are pure waste:
 * every one of them calls back into the engine, and for a filter cutoff that
 * means recomputing a coefficient and the comb's tuning to move nothing.
 *
 * So the slew snaps as soon as the gap is under one whole step. The renderer
 * reads bytes; a gap smaller than that cannot change what it sees. */
#define FM1_SLEW_SHIFT 3
#define FM1_SLEW_SNAP  256      /* one step, in Q8 */

/* CC -> parameter index + 1, 0 meaning unassigned. Built once at startup so
 * MIDI handling is a single array read per message. */
typedef struct {
    uint8_t voice[128];     /* channels 1-4 */
    uint8_t global[128];    /* channel 16 */
} fm1_ccmap_t;

static inline void fm1_ccmap_build(fm1_ccmap_t *m)
{
    uint8_t i, next = CC_AUTO_BASE;

    for (i = 0; i < 128; i++) { m->voice[i] = 0; m->global[i] = 0; }

    for (i = 0; i < NPARAM; i++) {
        uint8_t cc = FM1_PDEF[i].cc;
        if (cc == 0) {
            /* skip any CC already pinned by another parameter */
            while (next < 128 && m->voice[next]) next++;
            cc = next++;
        }
        if (cc < 128) m->voice[cc] = (uint8_t)(i + 1);
    }

    next = CC_AUTO_BASE;
    for (i = 0; i < NGPARAM; i++) {
        uint8_t cc = FM1_GDEF[i].cc;
        if (cc == 0) {
            while (next < 128 && m->global[next]) next++;
            cc = next++;
        }
        if (cc < 128) m->global[cc] = (uint8_t)(i + 1);
    }
}

#endif /* FM1_PARAMS_H */
