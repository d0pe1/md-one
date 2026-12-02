/* SPDX-License-Identifier: MIT
 *
 * Measure the WHOLE drone engine on the real pi32v2 -- four voices, combs,
 * drift, panning and the stereo mix, exactly as app_audio() will call it.
 *
 * The per-shape figures in docs/BRAIDS_PORT.md measure one bare oscillator.
 * This measures what actually ships, so it also catches the cost of the comb,
 * the per-sample pan and the saturating mix.
 *
 * Built and run by scripts/measure-drone-cycles.sh; see probe_braids.cc for
 * the harness details (mangled main, the .data copy, the halt breakpoint).
 */
#include <stddef.h>

#include "../engine/fm1_drone.h"

#include "probe.h"

#ifndef BLOCKS
#define BLOCKS 64
#endif
#ifndef VOICES_ON
#define VOICES_ON FM1_VOICES
#endif
#ifndef SHAPE
#define SHAPE braids::MACRO_OSC_SHAPE_TRIPLE_SAW
#endif
#ifndef F2_MODE          /* the second filter; F_OFF keeps figures comparable */
#define F2_MODE F_OFF
#endif
/* Global FX rack slots. Both OFF by default, so the headline figure stays
 * comparable with every earlier measurement. The rack is shared, so its cost
 * does NOT scale with VOICES_ON -- which is the whole reason it is here and
 * not in the voice. */
#ifndef RACK1
#define RACK1 FX_NONE
#endif
#ifndef RACK2
#define RACK2 FX_NONE
#endif
/* Two more channels, and a PARALLEL mode: every channel loaded, every
 * channel cabled straight to OUT, one voice feeding each.
 *
 * The chained default above models an insert chain and prices ONE channel
 * at a time, which is what every figure in docs/ was measured with. It is
 * not what anybody actually patches. The owner reached 92% on the device
 * with an effect on each of the four channels and a voice into each, and
 * that configuration could not be built here at all. */
#ifndef RACK3
#define RACK3 FX_NONE
#endif
#ifndef RACK4
#define RACK4 FX_NONE
#endif
#ifndef FX_PARALLEL
#define FX_PARALLEL 0
#endif
/* EQ bands to make active, and DRIVE. Both default off so the headline
 * figure stays comparable with every earlier measurement. */
#ifndef EQ_BANDS_ON
#define EQ_BANDS_ON 0
#endif
#ifndef DRIVE_ON
#define DRIVE_ON 0
#endif
#ifndef COMB_MIX
#define COMB_MIX 64
#endif
/* HOW MANY MATRIX SLOTS ARE ROUTED. Zero by default, which is what a new
 * patch is and what every earlier figure was measured at -- the per-voice
 * block this replaced cost nothing when unrouted either.
 *
 * It matters that both ends can be priced. An empty matrix should be very
 * nearly free (two compares a slot) and a full one is the worst case anybody
 * can build, so the pair of numbers is the whole answer and a single row
 * would be a claim about a typical patch nobody has. */
#ifndef MOD_SLOTS_ON
#define MOD_SLOTS_ON 0
#endif
/* What is actually in a voice, so the 41,000 cycles that are NOT Braids can
 * be taken apart. SLOT1 off and F1_MODE off together leave the bare
 * oscillator plus drift, envelope, pan and mix. */
#ifndef SLOT1
#define SLOT1 SL_COMB
#endif
/* F_OFF, which is what P_F1_TYPE defaults to in fm1_params.h and therefore
 * what every figure published before this knob existed was measured with.
 * Defaulting it to F_LP instead -- which I did -- silently added 65,000
 * cycles to any row built afterwards, and two measurements went out wrong
 * before the discrepancy showed up. A build knob that changes the default
 * configuration is not a knob, it is a different instrument. */
#ifndef F1_MODE
#define F1_MODE F_OFF
#endif
/* SLOPE on BOTH voice filters: FP_6, FP_12 or FP_24.
 *
 * FP_12 is what P_F1_POLE/P_F2_POLE default to in fm1_params.h, so this knob
 * changes nothing until it is asked to -- the same rule F1_MODE above was
 * written to enforce.
 *
 * It exists because without it the 24 dB path could not be priced here at
 * all. Two of the three slopes run a SECOND trapezoidal stage per sample per
 * filter, and the cascade also re-solves on every SLOPE or RES move; a probe
 * that can only build 12 dB measures the cheap half of the filter and calls
 * it the filter. A change to fm1_tpt.h that cost the cascade dearly would
 * have been invisible to every row in docs/.
 *
 * VSLOPE, not SLOPE, and probe_change.cc has spelled it that way all along.
 *
 * stmlib/dsp/dsp.h defines a FUNCTION-LIKE macro named SLOPE -- a one-pole
 * asymmetric follower -- and it arrived in this probe's include graph the
 * moment the engine grew a Plaits oscillator: fm1_drone.h -> fm1_plaits.h ->
 * stmlib/dsp/limiter.h -> stmlib/dsp/dsp.h.
 *
 * The collision was quiet in the worst way. MI's definition came first, so
 * the #ifndef guard below suppressed OURS, and the two uses further down
 * expanded to a function-like macro name with no arguments -- which the
 * preprocessor leaves alone, so the compiler saw a bare identifier and said
 * "use of undeclared identifier 'SLOPE'". The error named the symbol but not
 * the reason, and nothing in it pointed at an oscillator.
 *
 * Ours renamed rather than theirs #undef-ed: the vendored tree stays
 * untouched by rule, and a probe-local build knob is the thing that should
 * carry a probe-local name. scripts/measure-drone-cycles.sh passes -DVSLOPE
 * and reports it under that name. */
#ifndef VSLOPE
#define VSLOPE FP_12
#endif
/* HOW MANY OF THE FOUR MODULATION ENVELOPES ARE AWAKE.
 *
 * FM1_MOD_ENVS by default, which is not a choice this knob makes -- it is
 * what the ENGINE defaults to. G_EN*_SUS defaults to 127 and G_EN*_TRIG to
 * FREE, so all four are gated on at Init and sustain forever, and Render
 * advances each of them 256 times a block for as long as the instrument is
 * switched on. MOD_SLOTS_ON=0 therefore does NOT mean "no modulation": it
 * means four envelopes are being advanced for a matrix that reads none of
 * them, and every figure in docs/ already includes that.
 *
 * Lowering this drops the rest to SUSTAIN 0 with an instant attack and
 * decay, so they reach fm1_env_idle() within two samples and Render skips
 * them. The difference between MENV_ON=4 and MENV_ON=0 is what the four
 * cost. */
#ifndef MENV_ON
#define MENV_ON FM1_MOD_ENVS
#endif
/* HOW MANY NOTE EVENTS LAND INSIDE EACH BLOCK, each at its own sample.
 *
 * Zero by default, which is the common case by an enormous margin: the
 * owner's "full sixteenths at 145 BPM" is 9.7 notes a second across three
 * voices, or 0.06 events a block. Zero therefore has to stay free, and it is
 * the row every earlier figure in docs/ is comparable with.
 *
 * Above zero this prices the SPLIT: each event cuts the voice render in two,
 * so a block with N events pays N extra loop set-ups per affected voice plus
 * the enqueue and the drain. The offsets are spread with a stride coprime
 * with the block so no two events share a sample -- sharing one would merge
 * two cuts into one and undercount.
 *
 * The enqueue is included in the figure and is main-loop work on the device,
 * not interrupt work: this row is therefore slightly pessimistic about what
 * the audio ISR itself costs. */
#ifndef EVENTS
#define EVENTS 0
#endif

static fm1::Drone drone;
static int16_t out[FM1_BLOCK * 2];      /* stereo */

/* A fake 24 MHz counter the probe drives by hand, so an event can be placed
 * at an exact sample without a real timer. Bound only when EVENTS is set:
 * with no clock bound the engine stamps everything zero and places
 * everything at the block boundary, which is what every row measured before
 * sub-block timing existed. */
static uint32_t g_tk;
static uint32_t probe_clock(void) { return g_tk; }

extern "C" {
void *__dso_handle = 0;
int __cxa_atexit(void (*)(void *), void *, void *) { return 0; }

void *memset(void *d, int c, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}
void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    while (n--) *p++ = *q++;
    return d;
}
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    if (p < q) { while (n--) *p++ = *q++; }
    else { p += n; q += n; while (n--) *--p = *--q; }
    return d;
}
}

extern "C" {
extern uint32_t _data_start[], _data_end[], _data_load[];
extern uint32_t _bss_start[], _bss_end[];
}

extern "C" int main(void);

extern "C" int main(void)
{
    /* The probe crt0 copies neither; Braids' fn_table_ dispatch arrays are
     * initialised data and read as zeros without this. */
    {
        uint32_t *d = _data_start;
        const uint32_t *s = _data_load;
        while (d < _data_end) *d++ = *s++;
        for (uint32_t *b = _bss_start; b < _bss_end; b++) *b = 0;
    }

    drone.Init();

    /* Patch the FX in, not just switch it on. A channel with no cable out is
     * silent and costs nothing -- which is correct behaviour and would make a
     * measurement of "the effect is enabled" read as free. So: voices into
     * FX1, FX1 into FX2 if a second effect was asked for, and the last one
     * out. */
#if FX_PARALLEL
    {
        static const uint8_t kRack[4] = { RACK1, RACK2, RACK3, RACK4 };
        for (uint8_t f = 0; f < 4; f++) {
            drone.SetGlobal(G_FX(f, G_FX_TYPE), kRack[f]);
            if (kRack[f] != FX_NONE)
                drone.SetGlobal(G_FX(f, G_FX_DEST), DEST_OUT);
        }
    }
#else
    drone.SetGlobal(G_FX(0, G_FX_TYPE), RACK1);
    drone.SetGlobal(G_FX(1, G_FX_TYPE), RACK2);
    if (RACK1 != FX_NONE) {
        drone.SetGlobal(G_FX(0, G_FX_DEST),
                        RACK2 != FX_NONE ? DEST_FX2 : DEST_OUT);
        if (RACK2 != FX_NONE) drone.SetGlobal(G_FX(1, G_FX_DEST), DEST_OUT);
    }
#endif
    for (uint8_t v = 0; v < VOICES_ON; v++) {
        drone.SetParam(v, P_SHAPE,       (uint8_t)(SHAPE));
        /* The comb is a filter mode now; F1 in COMB mode is the chain this
         * probe has always measured. COMB_MIX keeps its name as the build
         * knob that selects it. */
        drone.SetParam(v, P_SL(0, P_SL_TYPE), SLOT1);
        drone.SetParam(v, P_F1_TYPE,          F1_MODE);
        drone.SetParam(v, P_SL(0, P_SL_MIX),  COMB_MIX);
        drone.SetParam(v, P_SL(0, P_SL_P2),   90);
        /* F2 defaults to bypass, so the headline figure stays comparable with
         * every earlier measurement. Build with -DF2_MODE=F_LP to price the
         * second filter. */
        drone.SetParam(v, P_F2_TYPE,     F2_MODE);
        drone.SetParam(v, P_F2_RES,      60);
        drone.SetParam(v, P_F1_POLE,     VSLOPE);
        drone.SetParam(v, P_F2_POLE,     VSLOPE);
        /* Through the FX when there is any, straight out otherwise. In
         * PARALLEL mode each voice gets its own channel, which is the
         * patch that costs 92% on the device. */
#if FX_PARALLEL
        drone.SetParam(v, P_DEST, (uint8_t)(DEST_FX1 + (v & 3)));
#else
        drone.SetParam(v, P_DEST, RACK1 != FX_NONE ? DEST_FX1 : DEST_OUT);
#endif
        for (int b = 0; b < EQ_BANDS_ON; b++)
            drone.SetParam(v, P_EQ(b, P_EQ_GAIN), 100);     /* a boost */
        drone.SetParam(v, P_DRIVE, DRIVE_ON);
        drone.SetParam(v, P_DRIFT_RATE,  20);
        /* P_DRIFT_DEPTH was split into two attenuverters when drift gained a
         * pitch path: P_FM is drift -> pitch, P_MOD is drift -> timbre, both
         * bipolar with 64 as no modulation. This probe went stale at that
         * change and stopped compiling, so the figures attributed to it came
         * from binaries built before the split, with drift reaching timbre
         * only. Driving both is the heavier and more honest case. */
        drone.SetParam(v, P_FM,          48);
        drone.SetParam(v, P_MOD,         48);
        drone.SetParam(v, P_PAN,         (uint8_t)(20 + v * 29));
        drone.NoteOn(v, (uint8_t)(29 + v * 7));
    }

    /* Fill the matrix. Spread across the sources and the targets rather
     * than thirty-two copies of one row: the evaluator branches on the
     * target's CATEGORY, and a run of identical rows would measure one
     * branch taken perfectly instead of the mix a real patch presents.
     *
     * The LFOs have to be running, or every row reads a source that is
     * sitting at zero -- which costs the same here (the amount is checked
     * before the source) but would make the per-sample consequences, the
     * filter and effect setters the matrix pushes, never fire. */
#if MOD_SLOTS_ON
    for (uint8_t n = 0; n < FM1_LFOS; n++) {
        drone.SetGlobal(G_LFO(n, G_LFO_RATE), (uint8_t)(40 + n * 15));
        drone.SetGlobal(G_LFO(n, G_LFO_AMT),  127);
    }
    for (uint8_t s = 0; s < MOD_SLOTS_ON && s < FM1_MD_SLOTS; s++) {
        drone.SetGlobal(G_MD(s, G_MD_SRC),
                        (uint8_t)(MD_SRC_LFO1 + (s % (MD_SRC_COUNT - 1))));
        drone.SetGlobal(G_MD(s, G_MD_TGT),
                        (uint8_t)(1 + (s * 7u) % (MT_NTARGET - 1)));
        drone.SetGlobal(G_MD(s, G_MD_CRV), (uint8_t)(s % MC_NCURVE));
        drone.SetGlobal(G_MD(s, G_MD_AMT), (uint8_t)(100 + (s & 7u)));
    }
#endif
    /* Put the envelopes this run does not want to the sleep the engine's
     * defaults never let them reach. */
    for (uint8_t n = MENV_ON; n < FM1_MOD_ENVS; n++) {
        drone.SetGlobal(G_EN(n, G_EN_ATK), 0);
        drone.SetGlobal(G_EN(n, G_EN_DEC), 0);
        drone.SetGlobal(G_EN(n, G_EN_SUS), 0);
    }

    drone.SnapParams();

    int32_t acc = 0;
#if EVENTS
    /* Ticks from the start of a block to each event's sample, worked out
     * ONCE -- the divisions must not land inside the timed loop or the
     * probe would charge the engine for its own arithmetic. */
    uint32_t ev_at[EVENTS];
    uint32_t base = 1u << 20;           /* not zero: block 0 has no previous */
    for (int e = 0; e < EVENTS; e++) {
        uint32_t frame = (uint32_t)(23 + e * 61) % FM1_BLOCK;
        ev_at[e] = (frame * FM1_TS_DEN + (FM1_TS_NUM - 1u)) / FM1_TS_NUM;
    }
    fm1_clock_bind(probe_clock);
    g_tk = base;
#endif
    for (int b = 0; b < BLOCKS; b++) {
#if EVENTS
        for (int e = 0; e < EVENTS; e++) {
            g_tk = base + ev_at[e];
            drone.NoteOn((uint8_t)(e % VOICES_ON),
                         (uint8_t)(40 + e), 100, g_tk);
        }
        /* 256 frames of ticks, to the nearest tick. */
        base += (FM1_BLOCK * FM1_TS_DEN + (FM1_TS_NUM - 1u)) / FM1_TS_NUM;
        g_tk = base;
#endif
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) out[i] = 0;
        drone.Render(out, FM1_BLOCK);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) acc += out[i];
    }

    RESULTS[3] = (uint32_t)acc;
    RESULTS[4] = (uint32_t)BLOCKS;
    RESULTS[5] = (uint32_t)VOICES_ON;
    p_check(1, 1);
    p_done();
    return 0;
}
