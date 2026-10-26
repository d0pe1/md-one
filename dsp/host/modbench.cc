/* SPDX-License-Identifier: MIT
 *
 * Per-block cost of the voice modulation destinations.
 *
 * Two scenes, because the question is two questions. An EMPTY matrix is the
 * common case and must cost almost nothing -- every new destination is a
 * compare on an array entry that is zero. A ROUTED matrix is what the added
 * setters actually cost, and they are only paid by a patch that asks for
 * them.
 *
 * Best-of-N over tens of thousands of blocks: a mean on a desktop measures
 * the scheduler, a minimum measures the code.
 */
#include <stdio.h>
#include <time.h>
#include <stdlib.h>

#include "../engine/fm1_drone.h"

#define BLOCKS 20000
#define REPS   7

static int16_t buf[FM1_BLOCK * 2];

/* FP_12 (the shipped default) or FP_24 (the cascade, where a resonance change
 * costs five integer square roots). Both are worth a number: the first is
 * what most patches pay, the second is the ceiling. */
static int g_poles = 2;

static void scene(fm1::Drone &d)
{
    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        d.SetParam(v, P_SHAPE, 3);
        /* Everything the new destinations touch is ON, so a gate that fires
         * has real work behind it: two filters at 24 dB (the cascade is the
         * expensive resonance path), two slots, and the drive stage. */
        d.SetParam(v, P_F1_TYPE, 1);
        d.SetParam(v, P_F1_POLE, (uint8_t)g_poles);
        d.SetParam(v, P_F1_RES, 90);
        d.SetParam(v, P_F2_TYPE, 1);
        d.SetParam(v, P_F2_POLE, (uint8_t)g_poles);
        d.SetParam(v, P_F2_RES, 90);
        d.SetParam(v, P_SL(0, P_SL_TYPE), SL_COMB);
        d.SetParam(v, P_SL(0, P_SL_MIX), 127);
        d.SetParam(v, P_SL(1, P_SL_TYPE), SL_RESO);
        d.SetParam(v, P_SL(1, P_SL_MIX), 127);
        d.SetParam(v, P_DRIVE, 40);
        d.SetGate(v, 1);
        d.NoteOn(v, (uint8_t)(40 + v * 5));
    }
    for (uint8_t k = 0; k < 4; k++) {
        d.SetGlobal(G_LFO(k, G_LFO_MODE), 0);
        d.SetGlobal(G_LFO(k, G_LFO_RATE), 80);
        d.SetGlobal(G_LFO(k, G_LFO_AMT), 127);
    }
    d.SnapParams();
}

static void row(fm1::Drone &d, int slot, int src, int tgt)
{
    d.SetGlobal((fm1_gidx_t)G_MD(slot, G_MD_SRC), (uint8_t)src);
    d.SetGlobal((fm1_gidx_t)G_MD(slot, G_MD_TGT), (uint8_t)tgt);
    d.SetGlobal((fm1_gidx_t)G_MD(slot, G_MD_CRV), (uint8_t)MC_LIN);
    d.SetGlobal((fm1_gidx_t)G_MD(slot, G_MD_AMT), (uint8_t)127);
}

static double run(fm1::Drone &d)
{
    double best = 1e30;
    for (int r = 0; r < REPS; r++) {
        struct timespec a, b;
        double ns;
        clock_gettime(CLOCK_MONOTONIC, &a);
        for (int i = 0; i < BLOCKS; i++) d.Render(buf, FM1_BLOCK);
        clock_gettime(CLOCK_MONOTONIC, &b);
        ns = ((double)(b.tv_sec - a.tv_sec) * 1e9
              + (double)(b.tv_nsec - a.tv_nsec)) / BLOCKS;
        if (ns < best) best = ns;
    }
    return best;
}

int main(int argc, char **argv)
{
    static fm1::Drone d;
    if (argc > 1) g_poles = atoi(argv[1]);
    double empty, routed;

    printf("sizeof(Drone)      %zu B\n", sizeof(fm1::Drone));
    printf("sizeof(DroneVoice) %zu B\n", sizeof(fm1::DroneVoice));
    printf("MD_NDEST %d  MT_NTARGET %d\n", (int)MD_NDEST, (int)MT_NTARGET);

    scene(d);
    (void)run(d);                       /* warm the caches and the branch PHT */
    empty = run(d);
    printf("empty  matrix:        %8.1f ns/block\n", empty);
    /* The same scene twice more, to say how much of any difference is the
     * machine rather than the code. */
    printf("empty  again:         %8.1f, %8.1f ns/block\n", run(d), run(d));

    /* THE ROWS THAT EXISTED BEFORE, so this number is comparable with the
     * one the previous build printed: three voices x (F1CUT, PITCH, S1P1). */
    scene(d);
    {
        int s = 0;
        for (int v = 0; v < FM1_VOICES; v++) {
            row(d, s++, MD_SRC_LFO1,     MT_VBASE + v * MD_NDEST + MD_F1CUT);
            row(d, s++, MD_SRC_LFO1 + 1, MT_VBASE + v * MD_NDEST + MD_PITCH);
            row(d, s++, MD_SRC_LFO1 + 2, MT_VBASE + v * MD_NDEST + MD_SL1P1);
        }
        d.SnapParams();
        (void)run(d);
        printf("old rows only (%2d):   %8.1f ns/block\n", s, run(d));
    }

    /* Every new destination routed on every voice, on top of those: the worst
     * case a patch can ask for, not a typical one. */
    scene(d);
    {
        int s = 0;
        for (int v = 0; v < FM1_VOICES; v++) {
            row(d, s++, MD_SRC_LFO1,     MT_VBASE + v * MD_NDEST + MD_F1CUT);
            row(d, s++, MD_SRC_LFO1 + 1, MT_VBASE + v * MD_NDEST + MD_PITCH);
            row(d, s++, MD_SRC_LFO1 + 2, MT_VBASE + v * MD_NDEST + MD_SL1P1);
            row(d, s++, MD_SRC_LFO1 + 2, MT_VBASE + v * MD_NDEST + MD_F1RES);
            row(d, s++, MD_SRC_LFO1 + 3, MT_VBASE + v * MD_NDEST + MD_F2RES);
            row(d, s++, MD_SRC_DRIFT,    MT_VBASE + v * MD_NDEST + MD_DRIVE);
            row(d, s++, MD_SRC_LFO1,     MT_VBASE + v * MD_NDEST + MD_FM);
            row(d, s++, MD_SRC_LFO1,     MT_VBASE + v * MD_NDEST + MD_MOD);
            row(d, s++, MD_SRC_LFO1 + 1, MT_VBASE + v * MD_NDEST + MD_SL1P2);
            row(d, s++, MD_SRC_LFO1 + 1, MT_VBASE + v * MD_NDEST + MD_SL2P2);
        }
        printf("routed rows: %d\n", s);
    }
    d.SnapParams();
    (void)run(d);
    routed = run(d);
    printf("every new dest routed: %7.1f ns/block\n", routed);

    /* ONE NEW DESTINATION AT A TIME, on all three voices. The worst case
     * above is a sum, and a sum does not say which term is large. */
    {
        static const struct { const char *n; int dest; } one[] = {
            { "FM",    MD_FM    }, { "MOD",   MD_MOD   },
            { "F1RES", MD_F1RES }, { "F2RES", MD_F2RES },
            { "DRIVE", MD_DRIVE },
            { "S1P2",  MD_SL1P2 }, { "S2P2",  MD_SL2P2 },
        };
        puts("");
        for (unsigned j = 0; j < sizeof one / sizeof one[0]; j++) {
            scene(d);
            for (int v = 0; v < FM1_VOICES; v++)
                row(d, v, MD_SRC_LFO1,
                    MT_VBASE + v * MD_NDEST + one[j].dest);
            d.SnapParams();
            (void)run(d);
            printf("  only %-6s x3 voices: %8.1f ns/block\n",
                   one[j].n, run(d));
        }
    }

    /* 256 samples at 44.1 kHz. */
    printf("block budget:  %8.1f ns  (empty %.2f%%, routed %.2f%% of it)\n",
           256.0 / 44100.0 * 1e9,
           empty / (256.0 / 44100.0 * 1e9) * 100.0,
           routed / (256.0 / 44100.0 * 1e9) * 100.0);
    return 0;
}
