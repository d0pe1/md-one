/* SPDX-License-Identifier: MIT
 *
 * WHAT A PARAMETER CHANGE COSTS, on the real pi32v2.
 *
 * Every other probe here measures cost PER SAMPLE. This one measures cost
 * PER EVENT: the work a setter does once, when something moves, which never
 * shows up in a steady-state figure and is exactly what the player hears as
 * a pop -- "not while not moving anything on the same patch".
 *
 * Built and run by scripts/measure-change-cycles.sh. Two builds per figure,
 * identical in everything but EVENT: the same SCENE, the same number of
 * blocks rendered, the same loop. EVENT=0 moves nothing, so the difference
 * between the two instruction counts is the change events and nothing else.
 *
 * CAVEAT, and it is the important one: the emulator retires one instruction
 * per cycle and models no cache. For arithmetic (the resonance solve) that is
 * a good lower bound. For a 32 KiB buffer clear it is NOT -- the clear also
 * evicts the whole 24 KB D-cache, and the blocks that follow it run cold.
 * The instruction count below is the floor; the device pays more.
 */
#include <stddef.h>

#include "../engine/fm1_drone.h"

#include "probe.h"

#ifndef REPS
#define REPS 8
#endif
#ifndef EVENT
#define EVENT 0
#endif
/* Which rack channel 1 holds while the loop runs, and at which slope.
 *   0 = FX_NONE   1 = FX_LP at 12 dB   2 = FX_LP at 24 dB   3 = FX_VERB
 * Chosen by the script to match the event, and set IDENTICALLY in the
 * EVENT=0 baseline build, so the scene never enters the subtraction. */
#ifndef SCENE
#define SCENE 0
#endif
/* Voice filter slope for the whole run: FP_12 or FP_24. */
#ifndef VSLOPE
#define VSLOPE FP_24
#endif

static fm1::Drone drone;
static int16_t out[FM1_BLOCK * 2];      /* stereo */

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
    {
        uint32_t *d = _data_start;
        const uint32_t *s = _data_load;
        while (d < _data_end) *d++ = *s++;
        for (uint32_t *b = _bss_start; b < _bss_end; b++) *b = 0;
    }

    drone.Init();

    /* An ordinary playing scene: every voice sounding, both filters on, one
     * effect channel cabled out. */
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        drone.SetParam(v, P_SHAPE, (uint8_t)braids::MACRO_OSC_SHAPE_TRIPLE_SAW);
        drone.SetParam(v, P_F1_TYPE, F_LP);
        drone.SetParam(v, P_F2_TYPE, F_LP);
        drone.SetParam(v, P_F1_POLE, VSLOPE);
        drone.SetParam(v, P_F2_POLE, VSLOPE);
        drone.SetParam(v, P_F1_RES, 90);
        drone.SetParam(v, P_F2_RES, 90);
        drone.SetParam(v, P_DEST, DEST_FX1);
        drone.NoteOn(v, (uint8_t)(29 + v * 7));
    }
    drone.SetGlobal(G_FX(0, G_FX_DEST), DEST_OUT);
#if   SCENE == 1
    drone.SetGlobal(G_FX(0, G_FX_TYPE), FX_LP);
#elif SCENE == 2
    drone.SetGlobal(G_FX(0, G_FX_TYPE), FX_LP);
    drone.SetGlobal(G_FX(0, G_FX_P(4)), 120);   /* slot 3 = SLOPE -> 24 dB */
#elif SCENE == 3
    drone.SetGlobal(G_FX(0, G_FX_TYPE), FX_VERB);
#endif
    drone.SnapParams();
    drone.Render(out, FM1_BLOCK);       /* so nothing below is a first run */

#if EVENT >= 19
    /* DIRECT SETTER COSTS. The events above go in through SetParam/SetGlobal,
     * and the SMOOTHED ones are therefore metered by the slew -- a setter only
     * runs on a block where the coarse byte moved, which is the right thing to
     * measure for "what does turning the knob cost" and the wrong thing for
     * "what does this setter cost". These call the setter itself, once per
     * iteration, against an EVENT=19 baseline that runs the same empty loop.
     *
     * Two objects on the stack of main rather than members of the Drone, so
     * the figure is the setter and not the dispatch that reaches it. */
    {
        static fm1::fm1_filter_t f;
        static fm1::fx_chan_t    fc;
        fm1::fm1_filter_init(&f);
        f.mode  = F_LP;
        f.poles = (EVENT == 21) ? FP_12 : FP_24;
        fm1::fx_chan_init(&fc);
        fc.type  = FX_LP;
        fc.poles = (EVENT == 24) ? FP_12 : FP_24;
        for (uint32_t r = 0; r < (uint32_t)REPS; r++) {
            uint8_t v = (uint8_t)(40 + (r & 63u));
            (void)v;
#if   EVENT == 20 || EVENT == 21     /* the voice filter's resonance solve */
            fm1::fm1_filter_set_res(&f, v);
#elif EVENT == 22                    /* the voice filter's cutoff push */
            fm1::fm1_filter_set_cut_p(&f, (int32_t)v << 7);
#elif EVENT == 23 || EVENT == 24     /* the rack filter's resonance solve */
            fm1::fx_lphp_set_res(&fc, v);
#elif EVENT == 25                    /* loading a type that reads no line */
            fc.type = FX_NONE; fm1::fx_chan_set_type(&fc, FX_LP);
#elif EVENT == 26                    /* THE 32 KiB LINE CLEAR, on its own */
            for (uint32_t i = 0; i < FM1_FX_LINE; i++) fc.line.s16[i] = 0;
#elif EVENT == 27                    /* loading a DELAY onto a dirty line */
            fc.type = FX_NONE; fc.line_dirty = 1;
            fm1::fx_chan_set_type(&fc, FX_DELAY);
#elif EVENT == 28                    /* loading a REVERB onto a dirty line */
            fc.type = FX_NONE; fc.line_dirty = 1;
            fm1::fx_chan_set_type(&fc, FX_VERB);
#elif EVENT == 29                    /* the same clear through the int32 view */
            for (uint32_t i = 0; i < FM1_FX_LINE / 2u; i++) fc.line.s32[i] = 0;
#endif
        }
        RESULTS[6] = (uint32_t)f.casc_k + (uint32_t)fc.casc_g
                   + (uint32_t)fc.line.s16[7];
    }
#endif

    for (uint32_t r = 0; r < (uint32_t)REPS; r++) {
        /* A SWEEP, not a toggle. A smoothed parameter reaches the engine
         * through the slew, and a +-1 alternation never changes the coarse
         * byte at all -- the accumulator snaps back before it lands, the
         * setter never runs, and the event measures zero. Walking the knob
         * is also what the player actually does and what a CC stream
         * actually sends, so the figure is per BLOCK OF A SWEEP. */
        uint8_t a = (uint8_t)(20 + (r & 63u));
        (void)a;
#if   EVENT == 1       /* FX type: a wire <-> a delay */
        drone.SetGlobal(G_FX(0, G_FX_TYPE), (r & 1u) ? FX_NONE : FX_DELAY);
#elif EVENT == 2       /* FX type: a wire <-> a reverb (the heaviest) */
        drone.SetGlobal(G_FX(0, G_FX_TYPE), (r & 1u) ? FX_NONE : FX_VERB);
#elif EVENT == 3       /* FX type: delay <-> lowpass, neither of them NONE */
        drone.SetGlobal(G_FX(0, G_FX_TYPE), (r & 1u) ? FX_DELAY : FX_LP);
#elif EVENT == 4       /* FX filter RES -- slope from SCENE */
        drone.SetGlobal(G_FX(0, G_FX_P(3)), a);
#elif EVENT == 6       /* FX filter CUT -- slope from SCENE */
        drone.SetGlobal(G_FX(0, G_FX_P(2)), a);
#elif EVENT == 7       /* reverb ROOM */
        drone.SetGlobal(G_FX(0, G_FX_P(2)), a);
#elif EVENT == 8       /* reverb DECAY */
        drone.SetGlobal(G_FX(0, G_FX_P(3)), a);
#elif EVENT == 9       /* ONE voice filter RES */
        drone.SetParam(0, P_F1_RES, a);
#elif EVENT == 10      /* every voice filter RES (FM1_VOICES x 2) */
        for (uint8_t v = 0; v < FM1_VOICES; v++) {
            drone.SetParam(v, P_F1_RES, a);
            drone.SetParam(v, P_F2_RES, a);
        }
#elif EVENT == 12      /* every voice filter CUT */
        for (uint8_t v = 0; v < FM1_VOICES; v++) {
            drone.SetParam(v, P_F1_CUT, a);
            drone.SetParam(v, P_F2_CUT, a);
        }
#elif EVENT == 14      /* a voice filter SLOPE change (re-enters the solve) */
        for (uint8_t v = 0; v < FM1_VOICES; v++)
            drone.SetParam(v, P_F1_POLE, (r & 1u) ? FP_12 : FP_24);
#endif
        /* The slew is what pushes a SMOOTHED parameter into the engine, so
         * the event is not complete until a block has run. Rendered the same
         * number of times in both builds, so the block itself cancels and
         * what survives the subtraction is the setter work. */
        drone.Render(out, FM1_BLOCK);
    }

    {
        int32_t acc = 0;
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) acc += out[i];
        RESULTS[3] = (uint32_t)acc;
    }
    RESULTS[4] = (uint32_t)REPS;
    RESULTS[5] = (uint32_t)EVENT;
    p_check(1, 1);
    p_done();
    return 0;
}
