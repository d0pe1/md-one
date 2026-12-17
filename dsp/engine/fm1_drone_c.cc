/* SPDX-License-Identifier: MIT */
#include "fm1_drone_c.h"

#include "fm1_drone.h"

/* The C header mirrors the parameter indices; keep them honest. */
static_assert(FD_P_ENV_MODE   == P_ENV_MODE,    "param mirror drifted");
static_assert(FD_P_ENV_ACRV   == P_ENV_ACRV,    "param mirror drifted");
static_assert(FD_P_ENV_RCRV   == P_ENV_RCRV,    "param mirror drifted");
static_assert(FD_P_STRUCT     == P_STRUCT,      "param mirror drifted");
static_assert(FD_G_EN_ACRV    == G_EN_ACRV,     "env slot mirror drifted");
static_assert(FD_G_EN_RCRV    == G_EN_RCRV,     "env slot mirror drifted");
static_assert(FD_G_FX_P1      == G_FX_P1,       "patchbay slot base mirror drifted");
static_assert(FD_FX_NPARM     == FM1_FX_NPARM,  "patchbay slot count mirror drifted");
static_assert(FD_ENV_M_DRONE  == ENV_M_DRONE,   "env mode mirror drifted");
static_assert(FD_ENV_M_DIGITAL == ENV_M_DIGITAL, "env mode mirror drifted");
static_assert(ENV_M_NMODES - 1 == 2,
              "envelope mode count changed -- update P_ENV_MODE max in fm1_params.h");
static_assert(FD_P_SHAPE      == P_SHAPE,       "param mirror drifted");
static_assert(FD_P_TIMBRE     == P_TIMBRE,      "param mirror drifted");
static_assert(FD_P_COLOR      == P_COLOR,       "param mirror drifted");
static_assert(FD_P_FM         == P_FM,          "param mirror drifted");
static_assert(FD_P_MOD        == P_MOD,         "param mirror drifted");
static_assert(FD_P_DRIFT_RATE == P_DRIFT_RATE,  "param mirror drifted");
static_assert(FD_P_OCTAVE     == P_OCTAVE,      "param mirror drifted");
static_assert(FD_P_DETUNE     == P_DETUNE,      "param mirror drifted");
static_assert(FD_P_GLIDE      == P_GLIDE,       "param mirror drifted");
static_assert(FD_P_F1_TYPE    == P_F1_TYPE,     "param mirror drifted");
static_assert(FD_P_F1_CUT     == P_F1_CUT,      "param mirror drifted");
static_assert(FD_P_F1_RES     == P_F1_RES,      "param mirror drifted");
static_assert(FD_P_F1_MIX     == P_F1_MIX,      "param mirror drifted");
static_assert(FD_P_F2_TYPE    == P_F2_TYPE,     "param mirror drifted");
static_assert(FD_P_F2_CUT     == P_F2_CUT,      "param mirror drifted");
static_assert(FD_P_F2_RES     == P_F2_RES,      "param mirror drifted");
static_assert(FD_P_F2_MIX     == P_F2_MIX,      "param mirror drifted");
static_assert(FD_F_OFF        == F_OFF,         "filter mode mirror drifted");
static_assert(FD_F_NOTCH      == F_NOTCH,       "filter mode mirror drifted");
static_assert(FD_P_SL_BASE    == P_SL_BASE,     "slot base mirror drifted");
static_assert(FD_P_SL_STRIDE  == P_SL_STRIDE,   "slot stride mirror drifted");
static_assert(FD_P_SL(1, FD_P_SL_MIX) == P_SL(1, P_SL_MIX), "slot index mirror drifted");
static_assert(FD_SLOTS        == FM1_SLOTS,     "slot count mirror drifted");
static_assert(FD_SL_COMB      == SL_COMB,       "slot type mirror drifted");
static_assert(FD_SL_NTYPES    == SL_NTYPES,     "slot type mirror drifted");
static_assert(FD_P_F1_POLE    == P_F1_POLE,     "param mirror drifted");
static_assert(FD_P_F2_POLE    == P_F2_POLE,     "param mirror drifted");
static_assert(FD_FP_24        == FP_24,         "filter slope mirror drifted");
static_assert(FD_MD_SL2P1     == MD_SL2P1,      "mod destination mirror drifted");
static_assert(FD_F_NMODES     == F_NMODES,      "filter mode mirror drifted");
static_assert(FD_P_EQ_BASE    == P_EQ_BASE,     "EQ base mirror drifted");
static_assert(FD_P_EQ_STRIDE  == P_EQ_STRIDE,   "EQ stride mirror drifted");
static_assert(FD_P_EQ(2, FD_P_EQ_MIX) == P_EQ(2, P_EQ_MIX), "EQ index mirror drifted");
static_assert(FD_EQ_BANDS     == EQ_BANDS,      "EQ band count mirror drifted");
static_assert(FD_EQB_PASS     == EQB_PASS,      "EQ mode mirror drifted");
static_assert(FD_EQB_NOTCH    == EQB_NOTCH,     "EQ mode mirror drifted");
static_assert(FD_P_DRIVE      == P_DRIVE,       "param mirror drifted");
static_assert(FD_P_ATTACK     == P_ATTACK,      "param mirror drifted");
static_assert(FD_P_HOLD       == P_HOLD,        "param mirror drifted");
static_assert(FD_P_DECAY      == P_DECAY,       "param mirror drifted");
static_assert(FD_P_SUSTAIN    == P_SUSTAIN,     "param mirror drifted");
static_assert(FD_P_RELEASE    == P_RELEASE,     "param mirror drifted");
static_assert(FD_P_LEVEL      == P_LEVEL,       "param mirror drifted");
static_assert(FD_P_PAN        == P_PAN,         "param mirror drifted");
static_assert(FD_P_MONO       == P_MONO,        "param mirror drifted");
static_assert(FD_P_DEST       == P_DEST,        "param mirror drifted");
static_assert(FD_P_OUT(3, FD_P_OUT_GAIN) == P_OUT(3, P_OUT_GAIN), "cable mirror drifted");
static_assert(FD_NODE_OUTS    == FM1_NODE_OUTS, "cable count mirror drifted");
static_assert(FD_NPARAM       == NPARAM,        "param mirror drifted");
static_assert(FD_NGPARAM      == NGPARAM,       "global mirror drifted");
static_assert(FD_G_GAIN       == G_GAIN,        "global mirror drifted");
static_assert(FD_G_V1_CH      == G_V1_CH,       "channel map mirror drifted");
static_assert(FD_G_V3_CH      == G_V3_CH,       "channel map mirror drifted");
static_assert(FD_G_VOICE_MODE == G_VOICE_MODE,  "voice mode mirror drifted");
static_assert(FD_VM_RANDOM    == VM_RANDOM,     "voice mode enum mirror drifted");
static_assert(FD_MIDICH_OMNI  == 17,            "a channel setting is OFF, 1..16, OMNI");
static_assert(FD_G_EN_BASE    == G_EN_BASE,     "mod envelope base mirror drifted");
/* Both sides by STRIDE - 1, so the pair compares the two blocks' ENDS
 * rather than one side's end against a control the other side has stopped
 * ending with. Written G_EN_LOOP before POLARITY was appended. */
static_assert(FD_G_EN(3, FD_G_EN_STRIDE - 1) == G_EN(3, G_EN_STRIDE - 1), "mod envelope index mirror drifted");
static_assert(FD_G_EN_POL     == G_EN_POL,      "mod envelope polarity mirror drifted");
static_assert(FD_MOD_ENVS     == FM1_MOD_ENVS,  "mod envelope count mirror drifted");
static_assert(FD_G_MIX_BASE   == G_MIX_BASE,    "mix bus base mirror drifted");
static_assert(FD_G_MIX(3, FD_G_MIX_PAN) == G_MIX(3, G_MIX_PAN), "mix bus index mirror drifted");
static_assert(FD_G_FX_BASE    == G_FX_BASE,     "patchbay base mirror drifted");
static_assert(FD_G_FX_STRIDE  == G_FX_STRIDE,   "patchbay stride mirror drifted");
static_assert(FD_G_FX(2, FD_G_FX_P(16)) == G_FX(2, G_FX_P(16)), "patchbay index mirror drifted");
static_assert(FD_G_FX_DEST    == G_FX_DEST,     "patchbay dest mirror drifted");
static_assert(FD_G_FX_OUT(3, 3, 1) == G_FX_OUT(3, 3, 1), "fx cable mirror drifted");
static_assert(FD_DEST_OFF     == DEST_OFF,      "dest mirror drifted");
static_assert(FD_DEST_FX1     == DEST_FX1,      "dest mirror drifted");
static_assert(FD_DEST_MIX1    == DEST_MIX1,     "dest mirror drifted");
static_assert(FD_MIX_CHANS    == FM1_MIX_CHANS, "mix channel count mirror drifted");
static_assert(FD_SCOPE_POINTS == FM1_SCOPE_POINTS, "scope length mirror drifted");
static_assert(FD_DEST_OUT     == DEST_OUT,      "dest mirror drifted");
static_assert(FD_DEST_NDEST   == DEST_NDEST,    "dest mirror drifted");
static_assert(FD_FX_CHORUS    == FX_CHORUS,     "effect type mirror drifted");
static_assert(FD_FX_NTYPES    == FX_NTYPES,     "effect type mirror drifted");
static_assert(FD_VOICES       == FM1_VOICES,    "voice count mirror drifted");
static_assert(FD_ENV_ATTACK   == ENV_ATTACK,    "envelope stage mirror drifted");
static_assert(FD_ENV_HOLD     == ENV_HOLD,      "envelope stage mirror drifted");
static_assert(FD_ENV_RELEASE  == ENV_RELEASE,   "envelope stage mirror drifted");
static_assert(FD_ENV_STAGES   == ENV_STAGES,    "envelope stage mirror drifted");
static_assert(FD_G_LFO_BASE   == G_LFO_BASE,    "LFO base mirror drifted");
static_assert(FD_G_LFO_STRIDE == G_LFO_STRIDE,  "LFO stride mirror drifted");
static_assert(FD_G_LFO(3, FD_G_LFO_MODE) == G_LFO(3, G_LFO_MODE), "LFO index mirror drifted");
static_assert(FD_LFOS         == FM1_LFOS,      "LFO count mirror drifted");
static_assert(FD_LFO_SMOOTH   == LFO_SMOOTH,    "LFO mode mirror drifted");
static_assert(FD_LFO_NMODES   == LFO_NMODES,    "LFO mode mirror drifted");
static_assert(FD_MD_NDEST     == MD_NDEST,      "mod destination mirror drifted");
static_assert(FD_MD_PAN       == MD_PAN,        "mod destination mirror drifted");
/* The seven added when the voice side of the matrix was widened. Each is a
 * literal on the C side, so each needs its own assertion -- FD_MD_NDEST
 * agreeing proves only that the COUNT matches, not that the entries line up,
 * and an enum reordered under a mirror that still counts right is exactly the
 * silent repoint these asserts exist for. */
static_assert(FD_MD_SL1P1     == MD_SL1P1,      "mod destination mirror drifted");
static_assert(FD_MD_FM        == MD_FM,         "mod destination mirror drifted");
static_assert(FD_MD_MOD       == MD_MOD,        "mod destination mirror drifted");
static_assert(FD_MD_F1RES     == MD_F1RES,      "mod destination mirror drifted");
static_assert(FD_MD_F2RES     == MD_F2RES,      "mod destination mirror drifted");
static_assert(FD_MD_DRIVE     == MD_DRIVE,      "mod destination mirror drifted");
static_assert(FD_MD_SL1P2     == MD_SL1P2,      "mod destination mirror drifted");
static_assert(FD_MD_SL2P2     == MD_SL2P2,      "mod destination mirror drifted");
static_assert(FD_MD_SRC_NONE  == MD_SRC_NONE,   "mod source mirror drifted");
static_assert(FD_MD_SRC_DRIFT == MD_SRC_DRIFT,  "mod source mirror drifted");
static_assert(FD_MD_SRC_ENV   == MD_SRC_ENV,    "mod source mirror drifted");
static_assert(FD_MD_SRC_EN1   == MD_SRC_EN1,    "mod source mirror drifted");
static_assert(FD_MD_SRC_VEL   == MD_SRC_VEL,    "mod source mirror drifted");
static_assert(FD_MD_SRC_KEY   == MD_SRC_KEY,    "mod source mirror drifted");
static_assert(FD_MD_SRC_RND   == MD_SRC_RND,    "mod source mirror drifted");
static_assert(FD_MD_SRC_RNDQ  == MD_SRC_RNDQ,   "mod source mirror drifted");
static_assert(FD_MD_SRC_MACRO1 == MD_SRC_MACRO1, "mod source mirror drifted");
static_assert(FD_MD_SRC_MACRO4 == MD_SRC_MACRO4, "mod source mirror drifted");
static_assert(FD_MD_SRC_LFO1   == MD_SRC_LFO1,  "mod source mirror drifted");
static_assert(FD_MD_SRC_COUNT == MD_SRC_COUNT,  "mod source mirror drifted");
/* The matrix. Every one of these is a literal on the C side and an enum on
 * the C++ side, and the target bases are the ones worth asserting: they are
 * arithmetic results, so a change to MD_NDEST or the voice count moves them
 * without anybody editing a number. */
static_assert(FD_G_MD_BASE    == G_MD_BASE,     "matrix base mirror drifted");
static_assert(FD_G_MD_STRIDE  == G_MD_STRIDE,   "matrix stride mirror drifted");
static_assert(FD_G_MD(31, FD_G_MD_AMT) == G_MD(31, G_MD_AMT), "matrix index mirror drifted");
static_assert(FD_MD_SLOTS     == FM1_MD_SLOTS,  "matrix slot count mirror drifted");
static_assert(FD_MT_VBASE     == MT_VBASE,      "target map mirror drifted");
static_assert(FD_MT_ABASE     == MT_ABASE,      "target map mirror drifted");
static_assert(FD_MT_FBASE     == MT_FBASE,      "target map mirror drifted");
static_assert(FD_MT_MBASE     == MT_MBASE,      "target map mirror drifted");
static_assert(FD_MT_GBASE     == MT_GBASE,      "target map mirror drifted");
static_assert(FD_MT_LBASE     == MT_LBASE,      "target map mirror drifted");
static_assert(FD_MT_EBASE     == MT_EBASE,      "target map mirror drifted");
static_assert(FD_MT_CBASE     == MT_CBASE,      "target map mirror drifted");
static_assert(FD_MT_NTARGET   == MT_NTARGET,    "target map mirror drifted");
static_assert(FD_MC_NCURVE    == MC_NCURVE,     "matrix curve mirror drifted");
static_assert(FD_MC_ABS       == MC_ABS,        "matrix curve mirror drifted");

/* The engine's state is about 87 KB -- four MacroOscillators at 17 KB each
 * plus the combs. The device's .data/.bss region is 96 KiB and the platform
 * already uses 12 KB of it, so this must live in .pool: a separate 336 KiB
 * region the linker script provides for exactly this (big zero-initialised
 * buffers). It is zeroed at boot and Init() sets everything anyway.
 *
 * FM1_POOL is empty on the host, where it is just a static. */
#if defined(__pi32v2__) || defined(FM1_TARGET)
#define FM1_POOL __attribute__((section(".pool")))
#else
#define FM1_POOL
#endif

static FM1_POOL fm1::Drone g_drone;
static FM1_POOL int16_t    g_mix[FM1_BLOCK * 2];
static fm1_ccmap_t         g_cc;        /* 256 bytes: .bss is fine */

extern "C" {

void fm1_drone_init(void)
{
    g_drone.Init();
    fm1_ccmap_build(&g_cc);
}

/* THE FOUR NOTE CALLS ONLY ENQUEUE, as of the pending-note-event change.
 *
 * What drone.c sees: a note, a gate or a strike takes effect ONE BLOCK after
 * it was handed over -- 5.805 ms, and never in the middle of a block the
 * interrupt is already rendering. Nothing on the firmware side has to change
 * for that:
 *
 * IT USED TO READ "UP TO 5.805 ms", and the "up to" was the problem. An
 * event applied at the next block boundary waits for however much of the
 * block was left when it arrived, which is a different number every time;
 * what a player hears from that is not latency but LOOSENESS. The engine
 * now places each event at the sample it was received at, inside the block
 * it lands in (dsp/shared/fm1_clock.h), so the delay is a constant. The two
 * stamped entry points below are for the one source whose arrival is
 * earlier than its hand-over -- USB MIDI waits in a ring for the main
 * loop -- and everything else is stamped at the call, which is when it
 * happened.
 *
 *   - apply_gates() reaches exactly the same state. It loops every voice and
 *     calls set_gate unconditionally, and the "only on an edge" test that
 *     kept it from re-gating the voices you did not touch is still there --
 *     it moved into the drain, where the gate byte it compares against now
 *     lives. A note_on queued ahead of apply_gates' set_gate(v, 1) has
 *     already raised that gate by the time the set_gate is applied, so it is
 *     the no-op it has always been. ORDER IS PRESERVED, which is what makes
 *     that true: one queue, drained front to back.
 *   - patch_apply's note_on / snap_params / apply_gates sequence survives for
 *     the same reason. snap_params lands the parameters immediately and does
 *     NOT discard the queued notes, so the notes are applied on the next
 *     block with the patch's octave and detune already in force.
 *   - voice_releases() and the DRONE / ANALOG / DIGITAL decision are
 *     untouched: the engine still releases whenever a note_off reaches it,
 *     and whether to send one is still drone.c's call.
 *
 * The one thing a caller may NOT do any more is read state back between the
 * call and the next block -- fm1_drone_env_stage() right after a note_on
 * reports the stage the note has not reached yet. Nothing in drone.c does. */
void fm1_drone_note_on(uint8_t v, uint8_t n, uint8_t vel)
{ g_drone.NoteOn(v, n, vel); }
void fm1_drone_note_off(uint8_t v)           { g_drone.NoteOff(v); }
void fm1_drone_strike(uint8_t v)             { g_drone.Strike(v); }
uint8_t fm1_drone_mix_meter(uint8_t c)       { return g_drone.MixMeter(c); }
uint8_t fm1_drone_sum_meter(void)            { return g_drone.SumMeter(); }
int32_t fm1_drone_env_value(uint8_t n)       { return g_drone.EnvValue(n); }
uint8_t fm1_drone_env_stage_mod(uint8_t n)   { return g_drone.ModEnvStage(n); }
uint8_t fm1_drone_scope(uint8_t i)           { return g_drone.Scope(i); }
void fm1_drone_set_gate(uint8_t v, uint8_t on) { g_drone.SetGate(v, on); }
void fm1_drone_note_on_at(uint8_t v, uint8_t n, uint8_t vel, uint32_t when)
{ g_drone.NoteOn(v, n, vel, when); }
void fm1_drone_set_gate_at(uint8_t v, uint8_t on, uint32_t when)
{ g_drone.SetGate(v, on, when); }

void fm1_drone_set_tempo(uint32_t fpq_q8) { g_drone.SetTempo(fpq_q8); }
void fm1_drone_set_param(uint8_t v, uint8_t p, uint8_t val) { g_drone.SetParam(v, p, val); }
uint8_t fm1_drone_get_param(uint8_t v, uint8_t p)           { return g_drone.GetParam(v, p); }
uint8_t fm1_drone_nudge_param(uint8_t v, uint8_t p, int32_t d, int snap)
{ return g_drone.NudgeParam(v, p, d, snap); }
/* NudgeGlobal has existed since the globals did and was never exposed, so
 * the UI had no way to move one by anything but a whole step. */
uint8_t fm1_drone_nudge_global(uint16_t p, int32_t d, int snap)
{ return g_drone.NudgeGlobal(p, d, snap); }

int fm1_drone_has_fine(uint8_t p)                           { return fm1::Drone::HasFine(p); }
int fm1_drone_has_fine_global(uint16_t p)                   { return fm1::Drone::HasFineGlobal(p); }
uint8_t fm1_drone_get_fine_global(uint16_t p)               { return g_drone.GetFineGlobal(p); }
uint8_t fm1_drone_get_fine(uint8_t v, uint8_t p)            { return g_drone.GetFine(v, p); }
void fm1_drone_set_fine(uint8_t v, uint8_t p, uint8_t f)    { g_drone.SetFine(v, p, f); }
void fm1_drone_set_global(uint16_t p, uint8_t val)          { g_drone.SetGlobal(p, val); }
uint8_t fm1_drone_get_global(uint16_t p)                    { return g_drone.GetGlobal(p); }
void fm1_drone_snap_params(void)                            { g_drone.SnapParams(); }
uint8_t fm1_drone_env_stage(uint8_t v)                      { return g_drone.EnvStage(v); }
int16_t fm1_drone_lfo_value(uint8_t n)                      { return g_drone.LfoValue(n); }
int16_t fm1_drone_mod_value(uint8_t s)                      { return g_drone.ModValue(s); }
int16_t fm1_drone_src_value(uint8_t s, uint8_t v)           { return g_drone.SrcValue(s, v); }

/* HOW MANY VOICES STAY ON THE MAIN CORE. The rest go to whatever
 * fm1_par_bind() was given; with nothing bound they come straight back and
 * this is a no-op, which is why it is safe to call unconditionally. */
void fm1_drone_set_split(uint8_t voices_here) { g_drone.SetSplit(voices_here); }
uint8_t fm1_drone_split(void)                 { return g_drone.Split(); }
void fm1_drone_set_pipeline(uint8_t on)       { g_drone.SetPipeline(on); }
uint8_t fm1_drone_pipeline(void)              { return g_drone.Pipelined(); }
uint8_t fm1_drone_pipe_live(void)             { return g_drone.PipeLive(); }

uint8_t fm1_drone_meter(uint8_t v)    { return g_drone.Meter(v); }
uint8_t fm1_drone_clipping(uint8_t v) { return g_drone.Clipping(v) ? 1u : 0u; }

const char *fm1_drone_param_name(uint8_t p)
{
    return (p < NPARAM && FM1_PDEF[p].name) ? FM1_PDEF[p].name : "?";
}

int fm1_drone_midi_cc(uint8_t channel, uint8_t cc, uint8_t value)
{
    if (cc > 127) return 0;

    if (channel < FM1_VOICES) {
        uint8_t p = g_cc.voice[cc];
        if (!p) return 0;
        g_drone.SetParam(channel, (uint8_t)(p - 1), value);
        return 1;
    }
    if (channel == 15) {
        uint16_t p = g_cc.global[cc];      /* index + 1: as wide as the index */
        if (!p) return 0;
        /* NOT (uint8_t): the map stores the index + 1 as a uint16_t exactly
         * so this subtraction can reach past 255, and narrowing it here
         * would hand CC-assigned globals above 255 to whatever index they
         * wrapped onto. */
        g_drone.SetGlobal((fm1_gidx_t)(p - 1), value);
        return 1;
    }
    /* THE GLOBAL PAGES, channels 5-7 (0-based 4-6). Every one of the 308
     * globals has an address here; see fm1_params.h.
     *
     * Tested LAST, after the voices and after channel 16, so neither of
     * those paths costs a single instruction more than it did -- the MIDI
     * gap is 1.072 ms and was 20, and that was not bought back to spend on
     * a branch that could just as well go at the end. What pays for the two
     * extra compares is a channel that previously did nothing at all.
     *
     * Note what is NOT here: no division, no table read, and no second copy
     * of fm1_ccmap_t. fm1_cc_page_global is two compares and a subtract. */
    {
        int page = (int)channel - FM1_CC_PAGE_CH0;
        if (page >= 0 && page < FM1_CC_PAGES) {
            int idx = fm1_cc_page_global(page, (int)cc);
            /* -1 is one of the reserved ten, or an address past the end of
             * the table on the last page. Either way it is not a parameter
             * and the message is NOT consumed: CC 123 on channel 5 has to
             * reach drone.c's All Notes Off, which is the whole reason the
             * skip list exists. */
            if (idx < 0) return 0;
            g_drone.SetGlobal((fm1_gidx_t)idx, value);
            return 1;
        }
    }
    return 0;
}

void fm1_drone_render_add(int32_t *out, uint32_t n)
{
    while (n) {
        uint32_t chunk = (n > FM1_BLOCK) ? FM1_BLOCK : n;

        for (uint32_t i = 0; i < chunk * 2u; i++) g_mix[i] = 0;
        g_drone.Render(g_mix, chunk);
        for (uint32_t i = 0; i < chunk * 2u; i++) out[i] += g_mix[i];

        out += chunk * 2u;
        n -= chunk;
    }
}

}  // extern "C"
