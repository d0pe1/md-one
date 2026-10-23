/* SPDX-License-Identifier: MIT
 *
 * Is it a tail, or is it echoes?
 *
 * The first reverb this instrument had was a four-line feedback delay
 * network. It passed every test written for it -- it decayed at the gain it
 * was told to, it stayed bounded, its two sides decorrelated -- and it
 * sounded like "a broken chirpy resonator mess", which it was. Nothing in
 * the suite measured the one property that makes a reverb a reverb.
 *
 * So this measures it. Two numbers, per 10 ms window of the impulse
 * response:
 *
 *   CREST   peak / RMS. A sparse reverb is isolated spikes against near
 *           silence and scores 6, 10, 20. A dense one is noise and scores
 *           about 3.5, which is what a Gaussian gives. This is the number
 *           that hears "chirpy".
 *
 *   ZCR     zero crossings per second. A tail built from a handful of
 *           recirculating echoes crosses at the pitch of its own modes; a
 *           diffuse one crosses at something like the signal bandwidth.
 *
 * Plus the decay envelope, because a dense tail that dies in a second is
 * also not a reverb, and the two failures look nothing alike.
 */
#include "../engine/fm1_drone.h"

#include <stdio.h>
#include <math.h>

using namespace fm1;

#define SR 44100

static fx_rack_t r;
static int32_t out_l[SR * 12];

/* An impulse through one FX channel, per-sample path, into out_l. */
static void impulse(uint8_t type, uint8_t p1, uint8_t p2, long n)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];

    fx_rack_init(&r);
    fx_chan_set_p1(&r.ch[0], p1);
    fx_chan_set_p2(&r.ch[0], p2);
    fx_chan_set_type(&r.ch[0], type);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;

    for (long i = 0; i < n; i++) {
        int32_t ol = 0, orr = 0;
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact;
        if (i == 0) { in_l[0] += 20000; in_r[0] += 20000; }
        nact = fx_rack_active(&r, act);
        fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
        r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
        out_l[i] = ol;
    }
}

static void density(const char *label, uint8_t p1, uint8_t p2)
{
    const long win = SR / 100;              /* 10 ms */
    long n = SR / 2;                        /* the first half second */

    impulse(FX_VERB, p1, p2, n);
    printf("\n  %s\n", label);
    printf("    ms     peak     rms   crest    zcr/s\n");
    for (long w = 0; w + win <= n; w += win * 2) {   /* every 20 ms */
        double sq = 0.0;
        int32_t peak = 0;
        long zc = 0;
        for (long i = w; i < w + win; i++) {
            int32_t v = out_l[i], a = v < 0 ? -v : v;
            if (a > peak) peak = a;
            sq += (double)v * (double)v;
            if (i > w && ((out_l[i - 1] < 0) != (v < 0))) zc++;
        }
        {
            double rms = sqrt(sq / (double)win);
            printf("  %5ld %8d %7.1f %7.2f %8.0f\n",
                   w * 1000 / SR, peak, rms,
                   rms > 0.5 ? peak / rms : 0.0,
                   (double)zc * 100.0);
        }
    }
}

static void envelope(const char *label, uint8_t p1, uint8_t p2, double secs)
{
    long n = (long)(secs * SR);
    long step = n / 12;
    impulse(FX_VERB, p1, p2, n);
    printf("\n  %s -- mean |L| per %.2f s\n    ", label, secs / 12.0);
    for (long w = 0; w + step <= n; w += step) {
        double s = 0.0;
        for (long i = w; i < w + step; i++) s += fabs((double)out_l[i]);
        printf("%6.1f ", s / (double)step);
    }
    printf("\n");
}

/* Wet against dry, driven continuously: a reverb whose wet is hotter than
 * its dry cannot be balanced with the MIX knob. */
static void level(uint8_t p1, uint8_t p2)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    int32_t peak = 0;
    double sq = 0.0;
    long n = SR * 4;

    fx_rack_init(&r);
    fx_chan_set_p1(&r.ch[0], p1);
    fx_chan_set_p2(&r.ch[0], p2);
    fx_chan_set_type(&r.ch[0], FX_VERB);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;

    for (long i = 0; i < n; i++) {
        int32_t ol = 0, orr = 0, a;
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact;
        /* A 220 Hz sine at 1.0, which is what a drone voice looks like. */
        int32_t s = (int32_t)(32000.0 * sin(2.0 * M_PI * 220.0 * (double)i / SR));
        in_l[0] += s; in_r[0] += s;
        nact = fx_rack_active(&r, act);
        fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
        r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
        a = ol < 0 ? -ol : ol;
        if (i > SR && a > peak) peak = a;        /* after it has filled */
        if (i > SR) sq += (double)ol * (double)ol;
    }
    {
        double rms = sqrt(sq / (double)(n - SR));
        printf("\n  continuous 220 Hz at 1.0, DECAY %d DAMP %d:\n", p1, p2);
        printf("    wet peak %d (%.2fx dry), wet rms %.0f (%.2fx dry)\n",
               peak, peak / 32000.0, rms, rms / (32000.0 / 1.4142));
    }
}

int main(void)
{
    printf("\nREVERB -- echo density in the first half second.\n");
    printf("Crest near 3.5 is noise (dense). 8 and up is separate echoes.\n");

    density("DECAY 100, DAMP 0", 100, 0);
    density("DECAY 127, DAMP 40", 127, 40);

    printf("\n\nDecay envelopes.\n");
    envelope("DECAY  10, DAMP 0", 10, 0, 3.0);
    envelope("DECAY  64, DAMP 0", 64, 0, 6.0);
    envelope("DECAY 127, DAMP 0", 127, 0, 12.0);
    envelope("DECAY 127, DAMP 100", 127, 100, 12.0);

    printf("\n\nLevel.\n");
    level(100, 40);
    level(127, 0);
    printf("\n");
    return 0;
}
