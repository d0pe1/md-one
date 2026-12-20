/* SPDX-License-Identifier: MIT
 *
 * TEMPO-SYNCED DELAY: does it land on the beat, and does it get there
 * without a click?
 *
 * THE CLAIMS, WRITTEN BEFORE THE MEASUREMENTS. docs/BUG_FAMILIES.md item 9 is that a
 * full suite of passing assertions can miss the only property that matters,
 * so these are stated as the things that would make the feature worthless
 * if they turned out to be false:
 *
 *   1. SYNC OFF changes nothing. Bit for bit, against a rack built without
 *      ever touching slot 5. If this fails the feature is a regression on
 *      every patch that already exists.
 *   2. The tempo estimator converges on a JITTERED pulse stream -- because
 *      a real one is jittered, and an estimator that only works on a
 *      perfect stream works nowhere.
 *   3. The echo lands on the subdivision. 1/4 at 120 BPM is 22050 frames.
 *   4. Triplets and dots are EXACT, not nearly right: 1/8T is exactly two
 *      thirds of a quarter and 1/8D exactly three quarters.
 *   5. A subdivision change does not CLICK. This is what the crossfade is
 *      for and what a naive implementation gets wrong.
 *   6. A subdivision change ARRIVES, at once, rather than gliding -- which
 *      is what the unmodified tap chase would do, taking 11.8 s to cross
 *      the range (FM1_FX_DSLEW).
 *   7. Tempo jitter inside the threshold does not re-snap for ever.
 *
 * Gotcha 8 applies throughout: when a number looks wrong, suspect this file
 * before suspecting the engine.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

#include "../engine/fm1_rack.h"
#include "../engine/fm1_enum.h"   /* fm1_band_* for K_SYDIV */
#include "../engine/fm1_transport.h"
#include "../engine/fm1_lfo.h"

using namespace fm1;

#define MAXF  200000u

static int fails;
static void ok(const char *what, int pass, const char *why)
{
    printf("  [%s] %s\n", pass ? "ok" : "FAIL", what);
    if (!pass) { printf("         %s\n", why); fails++; }
}

static int32_t *buf;            /* interleaved stereo, MAXF frames */

/* Run the rack for `frames`, with an impulse on frame `at` (or never). */
static void run(fx_rack_t *r, uint32_t frames, int32_t amp, uint32_t at)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    for (uint32_t i = 0; i < frames; i++) {
        for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;
        if (i == at) { in_l[0] = amp; in_r[0] = amp; }
        buf[2*i] = buf[2*i+1] = 0;
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact = fx_rack_active(r, act);
        fx_rack_sample(r, r->cursor, act, nact, in_l, in_r,
                       &buf[2*i], &buf[2*i+1]);
        r->cursor = (r->cursor + 1u) & FM1_FX_LMASK;
    }
}

/* The same, driven by a sine, returning the phase so a later call can
 * carry on from it -- a seam in the INPUT would be a step in the output
 * and this file's whole business is measuring steps. */
static uint32_t run_sine(fx_rack_t *r, uint32_t frames, int32_t amp,
                         double w, uint32_t ph0,
                         uint32_t chg_at, int chg_knob, int keep_fade)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    uint32_t ph = ph0;
    for (uint32_t i = 0; i < frames; i++) {
        /* THE CHANGE HAPPENS INSIDE THE LOOP, which is the only place it
         * can be measured. Done between two run() calls, the step lands
         * between the last sample of one buffer and the first of the next
         * -- and max_step, which starts at from+1, never looks there. The
         * negative control read 50 against a signal that should have
         * jumped 6000, which is what exposed it. */
        if (i == chg_at && chg_knob >= 0) {
            fx_chan_set_slot_q8(&r->ch[0], 1, (int32_t)chg_knob << 8);
            fx_rack_set_tempo(r, 22050u << 8);
            if (!keep_fade) r->ch[0].d_xf = 0u;
        }
        for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;
        int32_t s = (int32_t)(amp * sin(w * (double)ph));
        ph++;
        in_l[0] = s; in_r[0] = s;
        buf[2*i] = buf[2*i+1] = 0;
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact = fx_rack_active(r, act);
        fx_rack_sample(r, r->cursor, act, nact, in_l, in_r,
                       &buf[2*i], &buf[2*i+1]);
        r->cursor = (r->cursor + 1u) & FM1_FX_LMASK;
    }
    return ph;
}

static uint32_t peak_at(uint32_t from, uint32_t to)
{
    uint32_t best = from; int32_t mag = -1;
    for (uint32_t i = from; i < to; i++) {
        int32_t v = buf[2*i]; if (v < 0) v = -v;
        if (v > mag) { mag = v; best = i; }
    }
    return best;
}

/* The largest jump between adjacent output samples -- a click, measured. */
static int32_t max_step(uint32_t from, uint32_t to)
{
    int32_t worst = 0;
    for (uint32_t i = from + 1; i < to; i++) {
        int32_t d = buf[2*i] - buf[2*(i-1)];
        if (d < 0) d = -d;
        if (d > worst) worst = d;
    }
    return worst;
}

static void delay_chan(fx_rack_t *r, uint8_t timeknob, uint8_t fbk)
{
    fx_rack_init(r);
    fx_chan_set_slot_q8(&r->ch[0], 1, (int32_t)timeknob << 8);
    fx_chan_set_slot_q8(&r->ch[0], 2, (int32_t)fbk << 8);
    fx_chan_set_type(&r->ch[0], FX_DELAY);
    fx_chan_set_dest(&r->ch[0], DEST_OUT);
}

/* The knob value that selects subdivision `d`, asked of the engine's own
 * mapping rather than computed here -- the file it would disagree with is
 * the one under test.
 *
 * IT IS THE TIME KNOB NOW, not SYNC. SYNC became a plain switch and the
 * subdivision moved onto the control it modifies, so "which knob position
 * is 1/8" is a question about slot 1. */
static uint8_t knob_for(uint8_t d)
{
    for (uint32_t v = 0; v < 128u; v++)
        if (fm1_sy_from_knob((uint8_t)v) == d) return (uint8_t)v;
    return 0;
}

/* Put channel 0 on subdivision `d`: the switch on, and TIME where that
 * division lives. Slot 1 FIRST, because slot 5 reads it to decide which
 * division the switch is turning on. */
static void sync_to(fx_rack_t *r, uint8_t d)
{
    fx_chan_set_slot_q8(&r->ch[0], 1, (int32_t)knob_for(d) << 8);
    fx_chan_set_slot_q8(&r->ch[0], 5, 127 << 8);
}

int main(void)
{
    buf = (int32_t *)malloc(sizeof(int32_t) * 2u * MAXF);
    if (!buf) return 1;
    printf("tempo-synced delay\n\n");

    /* --- 1. SYNC OFF IS THE ENGINE THAT WAS THERE BEFORE ---------------- */
    {
        fx_rack_t a, b;
        const size_t N = sizeof(int32_t) * 2u * 40000u;
        delay_chan(&a, 70, 60);
        run(&a, 40000u, 20000, 0u);
        int32_t *ref = (int32_t *)malloc(N);
        memcpy(ref, buf, N);

        delay_chan(&b, 70, 60);
        fx_chan_set_slot_q8(&b.ch[0], 5, 0);        /* SYNC = OFF, explicitly */
        fx_rack_set_tempo(&b, 22050u << 8);         /* and a tempo it must ignore */
        run(&b, 40000u, 20000, 0u);

        printf("    40000 frames, feedback 60, a tempo pushed at a SYNC-OFF delay\n");
        ok("SYNC off is bit-identical to the delay that shipped",
           memcmp(ref, buf, N) == 0,
           "the sync path is reachable with the knob at zero");
        free(ref);
    }

    /* --- 2. THE ESTIMATOR, ON A JITTERED STREAM ------------------------- */
    {
        fm1_transport_t t;
        fm1_transport_reset(&t);
        fm1_transport_start(&t);

        /* 120 BPM at 44.1 kHz: 22050 frames a quarter, 918.75 a pulse. The
         * jitter is +-40 frames, about a millisecond, which is the order
         * this file's own header blames on ClyphX and Live's main thread.
         * Deterministic, so a failure reproduces. */
        const double TRUE_FPP = 22050.0 / 24.0;
        uint32_t frame = 0, seed = 12345u;
        for (uint32_t p = 0; p < 96u; p++) {          /* one bar */
            seed = seed * 1103515245u + 12345u;
            int32_t j = (int32_t)((seed >> 16) % 81u) - 40;
            frame = (uint32_t)((double)(p + 1) * TRUE_FPP + j);
            fm1_transport_tick(&t, frame);
        }
        double got = (double)fm1_transport_fpq_q8(&t) / 256.0;
        double err = fabs(got - 22050.0) / 22050.0 * 100.0;
        printf("    after one bar of jittered pulses: %.1f frames/quarter"
               " (want 22050, %.3f%% off)\n", got, err);
        ok("the tempo estimate converges inside one bar", err < 1.0,
           "the smoothing is too slow, or the jitter is getting through");

        /* An outlier must not drag it: one pulse at four times the gap. */
        uint32_t before = fm1_transport_fpq_q8(&t);
        frame += 4u * (uint32_t)TRUE_FPP;
        fm1_transport_tick(&t, frame);
        printf("    one pulse arriving 4x late: %u -> %u (Q8)\n",
               before, fm1_transport_fpq_q8(&t));
        ok("an outlying pulse is dropped, not averaged in",
           fm1_transport_fpq_q8(&t) == before,
           "a USB stall would drag the delay time off for half a bar");

        /* And the estimate survives stop/start: a loop point is not a
         * tempo change. */
        uint32_t kept = fm1_transport_fpq_q8(&t);
        fm1_transport_stop(&t);
        fm1_transport_start(&t);
        ok("the tempo survives stop/start",
           fm1_transport_fpq_q8(&t) == kept,
           "every loop would re-learn the tempo and slide for half a bar");
    }

    /* --- 3 & 4. THE ARITHMETIC: WHERE EACH SUBDIVISION ASKS TO SIT ------ */
    {
        const uint32_t fpq = 22050u << 8;           /* 120 BPM */
        struct { uint8_t d; const char *n; double want; } T[] = {
            { FM1_SY_16, "1/16",  22050.0 / 4.0 },
            { FM1_SY_8T, "1/8T",  22050.0 / 3.0 },
            { FM1_SY_8,  "1/8",   22050.0 / 2.0 },
            { FM1_SY_8D, "1/8D",  22050.0 * 3.0 / 4.0 },
            { FM1_SY_4,  "1/4",   22050.0 },
            { FM1_SY_4D, "1/4D",  22050.0 * 1.5 },
        };
        int exact = 1;
        printf("    at 120 BPM:\n");
        for (unsigned i = 0; i < sizeof T / sizeof *T; i++) {
            double g = (double)fm1_fx_sync_q8(fpq, T[i].d) / 256.0;
            printf("      %-5s want %9.2f  got %9.2f\n", T[i].n, T[i].want, g);
            if (fabs(g - T[i].want) > 1.0) exact = 0;
        }
        ok("every subdivision, triplets and dots included, is exact", exact,
           "the numerator is being divided before it is multiplied");

        /* The long end clamps rather than wrapping: a bar at 120 BPM is
         * 2 s and the line reaches 1.485. */
        int32_t bar = fm1_fx_sync_q8(fpq, FM1_SY_1);
        printf("      1 BAR wants %9.2f  got %9.2f (the line's limit)\n",
               22050.0 * 4.0, (double)bar / 256.0);
        ok("a subdivision past the line's reach clamps, it does not wrap",
           bar == (FM1_FX_DMAX << 8),
           "a long sync would alias onto some short delay time");

        ok("no clock means no sync, rather than a zero-length delay",
           fm1_fx_sync_q8(0u, FM1_SY_4) == 0,
           "an unplugged instrument would snap its delay to nothing");
    }

    /* --- 3 & 6. THE AUDIO: LANDING, AND ARRIVING AT ONCE ---------------- */
    {
        fx_rack_t r;
        delay_chan(&r, 70, 0);                      /* one echo, no tail */
        sync_to(&r, FM1_SY_8);
        fx_rack_set_tempo(&r, 22050u << 8);

        run(&r, 30000u, 20000, 0u);
        uint32_t at = peak_at(100u, 30000u);
        printf("    1/8 at 120 BPM: echo at frame %u (want 11025)\n", at);
        ok("the echo lands on the subdivision", at > 11000u && at < 11060u,
           "the tap is not where the tempo says it is");

        /* IMMEDIACY. Change to 1/4 and look for the echo at 22050 on the
         * very next impulse. A glide at FM1_FX_DSLEW would still be most
         * of a sweep away from it. */
        sync_to(&r, FM1_SY_4);
        fx_rack_set_tempo(&r, 22050u << 8);
        run(&r, 40000u, 20000, 0u);
        at = peak_at(100u, 40000u);
        printf("    changed to 1/4: echo at frame %u (want 22050)\n", at);
        ok("a subdivision change arrives at once, it does not glide there",
           at > 21900u && at < 22200u,
           "the tap is still walking: sync is gliding instead of snapping");
    }

    /* --- 5. THE CLICK --------------------------------------------------- */
    {
        /* A SINE, AND NOT AN IMPULSE TRAIN, which is the second thing this
         * test was. With impulses the line is mostly ZERO, so moving the
         * tap lands in a gap between echoes and the window comes out
         * silent -- the assertion passed, the level check beside it did
         * not, and silence having no clicks in it was all it had ever
         * proved. Gotcha 8, found by the guard rather than by listening.
         *
         * A sine fills the line everywhere, so both taps read real audio
         * whatever the subdivision, and its own sample-to-sample steps are
         * small and bounded -- which is what makes a discontinuity stand
         * out instead of hiding among the signal's own jumps.
         *
         * MEASURED AGAINST THE SIGNAL'S OWN LARGEST STEP, not an absolute
         * number: the question is only whether the CHANGE adds one bigger
         * than the audio already had. */
        /* 1/16 TO 1/8, AND NOT 1/8 TO 1/4, which is the third thing this
         * test was and the most interesting failure of the three.
         *
         * 1/8 is 11025 samples (rate stage 0) and 1/4 is 22050 (stage 1).
         * Crossing that boundary does not click AT ALL, and the negative
         * control is what proved it: the read offset is `d_q8 >> sh`, so
         * doubling the time and the shift together leaves the tap on the
         * SAME LINE POSITION. What changes is the rate the line is written
         * at from then on, so the delay arrives at its new time gradually,
         * as the buffer refills -- audible as a slow re-rating over one
         * delay length, never as a step. Worth knowing and not what this
         * test is for.
         *
         * 1/16 (5512) to 1/8 (11025) stays inside stage 0, so the tap
         * really does jump through a line written at one consistent rate.
         * That is the case the crossfade exists for.
         *
         * 220 Hz, deliberately: the worst case is half a period of offset
         * across the 5512.5-sample jump, which wants f = 8n + 4, and 220
         * is n = 27. The tap lands at the opposite phase, so a bare jump
         * makes the largest step this signal can produce. An earlier
         * version used 220 Hz against the 11025 jump, where it fits
         * exactly 55 times and lands on an IDENTICAL phase -- a click test
         * whose click had been tuned away by accident. */
        const double W = 2.0 * 3.14159265358979 * 220.0 / 44100.0;
        uint32_t ph = 0;
        fx_rack_t r;
        delay_chan(&r, 70, 100);
        sync_to(&r, FM1_SY_16);
        fx_rack_set_tempo(&r, 22050u << 8);

        /* Fill the line and let the feedback settle. */
        ph = run_sine(&r, 30000u, 12000, W, ph, 0u, -1, 1);
        int32_t quiet = max_step(20000u, 30000u);

        /* THE NEGATIVE CONTROL. Make the same jump with the crossfade
         * switched off and confirm this measurement can SEE a click --
         * otherwise a green result below says nothing about the fade, only
         * that the metric is blind. The state is poked directly because
         * there is no supported way to ask for a bad delay. */
        {
            fx_rack_t bad = r;
            run_sine(&bad, 4000u, 12000, W, ph,
                     2000u, (int)knob_for(FM1_SY_8), 0);   /* no fade */
            int32_t naked = max_step(0u, 4000u);
            printf("    the same jump with the fade disabled: max step %d"
                   " (steady %d)\n", naked, quiet);
            ok("the measurement can detect a click when there is one",
               naked > quiet * 3 + 64,
               "this metric is blind: a green result below would mean nothing");
        }

        run_sine(&r, 4000u, 12000, W, ph,
                 2000u, (int)knob_for(FM1_SY_8), 1);       /* with the fade */
        int32_t during = max_step(0u, 4000u);

        /* THE WINDOW MUST CONTAIN AUDIO, or this measures nothing. */
        int32_t lvl = 0;
        for (uint32_t i = 0; i < 4000u; i++) {
            int32_t v = buf[2*i]; if (v < 0) v = -v;
            if (v > lvl) lvl = v;
        }
        printf("    steady tail max step %d, across the change %d"
               " (peak in the window %d)\n", quiet, during, lvl);
        ok("the crossfade window actually contains audio", lvl > 500,
           "this test is measuring silence and proving nothing");
        ok("a subdivision change adds no step the audio did not already have",
           during <= quiet * 3 + 64,
           "the crossfade is not covering the jump: this is the click");
    }

    /* --- 7. JITTER DOES NOT RE-SNAP FOR EVER ---------------------------- */
    {
        fx_rack_t r;
        delay_chan(&r, 70, 0);
        sync_to(&r, FM1_SY_4);
        fx_rack_set_tempo(&r, 22050u << 8);
        run(&r, 2000u, 0, MAXF);                    /* let any fade finish */

        /* Wobble the tempo by a quarter of a percent, a hundred times --
         * which is what a live estimator does for ever. */
        int snapped = 0;
        for (uint32_t i = 0; i < 100u; i++) {
            fx_rack_set_tempo(&r, (22050u + (i & 1u ? 50u : 0u)) << 8);
            if (r.ch[0].d_xf != 0u) snapped++;
        }
        printf("    100 tempo wobbles of 0.23%%: %d started a crossfade\n",
               snapped);
        ok("jitter inside the threshold does not re-snap", snapped == 0,
           "the delay would sit in a permanent crossfade");

        /* But a real change does take, immediately. */
        fx_rack_set_tempo(&r, (22050u * 3u / 2u) << 8);     /* 80 BPM */
        printf("    a genuine 50%% tempo change: crossfade %s\n",
               r.ch[0].d_xf ? "started" : "DID NOT START");
        ok("a real tempo change is taken at once", r.ch[0].d_xf != 0u,
           "the threshold is swallowing real changes too");
    }

    /* --- 8. THE LFOs TAKE THE SAME CLOCK -------------------------------
     *
     * The delay's machinery and the LFOs' share FM1_SY_NUM/DEN, so this is
     * the same question in different units: a delay wants a TIME in
     * samples, an LFO wants an INCREMENT per block. What is NOT shared is
     * the route there -- fm1_lfo_sync_inc goes through the FPU, because
     * 2^48*den/(fpq*num) needs the 64-bit divide the gate bans -- so it
     * gets measured rather than assumed. */
    {
        const uint32_t fpq = 22050u << 8;           /* 120 BPM */
        struct { uint8_t d; const char *n; double want; } T[] = {
            { FM1_SY_16, "1/16",  22050.0 / 4.0 / 256.0 },
            { FM1_SY_8T, "1/8T",  22050.0 / 3.0 / 256.0 },
            { FM1_SY_8,  "1/8",   22050.0 / 2.0 / 256.0 },
            { FM1_SY_4,  "1/4",   22050.0        / 256.0 },
            { FM1_SY_1,  "1 BAR", 22050.0 * 4.0  / 256.0 },
        };
        int exact = 1;
        printf("    LFO period at 120 BPM, in blocks of 256 frames:\n");
        for (unsigned i = 0; i < sizeof T / sizeof *T; i++) {
            /* COUNTED BY RUNNING THE LFO, not by inverting the increment:
             * inverting it would agree with a wrong increment, which is
             * recurring bug family 4. */
            fm1_lfo_t l;
            fm1_lfo_init(&l, 1u);
            fm1_lfo_set_inc(&l, fm1_lfo_sync_inc(fpq, T[i].d));
            uint32_t last = l.phase, n, got = 0;
            for (n = 1; n < 20000u; n++) {
                fm1_lfo_block(&l);
                if (l.phase < last) { got = n; break; }     /* wrapped */
                last = l.phase;
            }
            printf("      %-5s want %8.2f  got %5u\n", T[i].n, T[i].want, got);
            /* Within one block: the counter is integral, so a cycle 43.07
             * blocks long can only be seen to wrap on 43 or 44. */
            if (!got || (double)got < T[i].want - 1.0
                     || (double)got > T[i].want + 1.0) exact = 0;
        }
        ok("a synced LFO's period is the subdivision", exact,
           "the increment is wrong, or the FPU path did not survive");

        /* AND IT FOLLOWS THE TEMPO. Half the tempo is twice the period --
         * the property that tells sync apart from a rate that merely
         * happened to be right once. */
        uint32_t a = fm1_lfo_sync_inc(22050u << 8, FM1_SY_4);
        uint32_t b = fm1_lfo_sync_inc(44100u << 8, FM1_SY_4);   /* 60 BPM */
        double ratio = b ? (double)a / (double)b : 0.0;
        printf("    120 BPM inc %u, 60 BPM inc %u, ratio %.4f (want 2.0)\n",
               a, b, ratio);
        ok("halving the tempo doubles the period",
           ratio > 1.999 && ratio < 2.001,
           "the LFO is not tracking the clock, it was just set once");

        ok("no clock means no sync, rather than a stopped LFO",
           fm1_lfo_sync_inc(0u, FM1_SY_4) == 0u,
           "an unplugged instrument would freeze its modulation");

        {   /* SYNC OFF CHANGES NOTHING -- check 1's claim, for the LFO. */
            fm1_lfo_t x, y;
            int same = 1;
            fm1_lfo_init(&x, 7u); fm1_lfo_init(&y, 7u);
            fm1_lfo_set_rate_q8(&x, 64 << 8);
            fm1_lfo_set_rate_q8(&y, 64 << 8);
            if (x.base_inc != y.base_inc || x.sync != 0u) same = 0;
            for (uint32_t i = 0; i < 500u; i++)
                if (fm1_lfo_block(&x) != fm1_lfo_block(&y)) same = 0;
            ok("an LFO with SYNC off is the LFO that shipped", same,
               "the sync path is reachable with the control at zero");
        }
    }

    /* --- 9. THE SPREAD FRACTION ----------------------------------------
     *
     * The knob stays 128 continuous positions and the label is the NEAREST
     * small fraction, so this answers the question the choice was made
     * without a number for: how far off can the printed fraction be?
     *
     * MEASURED, NOT ASSERTED. The bound is not uniform -- fractions are
     * dense around 1/2 and sparse just under 1/1 -- so a figure written
     * into a comment would be a guess about the worst corner. The pass
     * condition is the one that is actually an invariant: the fraction
     * returned is the CLOSEST one available, found by brute force here and
     * by a single pass there. The error is printed as a fact.
     *
     * The three anchors must come out EXACT and unmarked. A '~' in front
     * of "1/2" at the ping-pong setting would be a bug in the marker
     * rather than in the arithmetic, and it is the marker the honesty of
     * the whole label rests on. */
    {
        double worst = 0.0;
        int worst_v = 0, marked = 0, nearest = 1, marks_ok = 1;
        unsigned wn = 1u, wd = 1u;

        for (uint32_t v = 0; v < 128u; v++) {
            uint8_t n = 1u, d = 1u;
            uint8_t bare = fm1_fx_dly_spread_frac((uint8_t)v, &n, &d);
            double want = (double)fm1_fx_dly_spread((uint8_t)v) / 256.0;
            double got  = (double)n / (double)d;
            double err  = fabs(got - want) / want;
            char s[FM1_SPF_STRMAX];

            if (!bare) marked++;
            if (err > worst) { worst = err; worst_v = (int)v; wn = n; wd = d; }

            /* Is anything closer? */
            for (uint32_t dd = 1u; dd <= FM1_SPF_DMAX; dd++)
                for (uint32_t nn = 1u; nn <= dd; nn++)
                    if (fabs((double)nn / (double)dd - want) < fabs(got - want) - 1e-12)
                        nearest = 0;

            /* The marker must agree with exactness, both ways round. */
            fm1_fx_dly_spread_str((uint8_t)v, s);
            if ((s[0] == '~') == (bare != 0u)) marks_ok = 0;
        }

        printf("    worst case: knob %d prints %u/%u, off by %.2f%%\n",
               worst_v, wn, wd, worst * 100.0);
        printf("    %d of 128 positions are past the %u%% threshold"
               " and carry '~'\n", marked, (unsigned)FM1_SPF_MARK_PCT);

        /* THE LONGEST THING THIS CAN PRINT, measured rather than reasoned
         * about, because it is what decides whether the label fits the
         * knob column on the panel. "~13/16" is six characters; so was the
         * "T/1.50" it replaces. */
        {
            size_t widest = 0;
            int wide_v = 0;
            char s[FM1_SPF_STRMAX], wide[FM1_SPF_STRMAX];
            wide[0] = 0;
            for (uint32_t v = 0; v < 128u; v++) {
                fm1_fx_dly_spread_str((uint8_t)v, s);
                if (strlen(s) > widest) {
                    widest = strlen(s);
                    wide_v = (int)v;
                    strcpy(wide, s);
                }
            }
            printf("    widest label: knob %d prints \"%s\", %u characters\n",
                   wide_v, wide, (unsigned)widest);
            ok("the widest SPREAD label still fits a knob column",
               widest <= 6u,
               "the label is wider than the T/1.50 it replaced");
        }

        ok("the fraction printed is the closest one there is", nearest,
           "a nearer fraction exists at the same denominator limit");
        ok("the '~' marks exactly the positions past the threshold", marks_ok,
           "an audible rounding is printed bare, or a close one is hedged");

        {
            const uint8_t land[3] = { 0u, 64u, 127u };
            const char *want[3]   = { "1/1", "1/2", "1/4" };
            int land_ok = 1;
            for (int k = 0; k < 3; k++) {
                char s[FM1_SPF_STRMAX];
                fm1_fx_dly_spread_str(land[k], s);
                printf("    knob %3d -> %-6s (want %s)\n",
                       land[k], s, want[k]);
                if (strcmp(s, want[k]) != 0) land_ok = 0;
            }
            ok("the three anchors read as exact fractions", land_ok,
               "a landmark is hedged, or is the wrong fraction entirely");
        }
    }

    /* --- 10. A SYNCED TIME MUST NOT BE SLEWED ---------------------------
     *
     * This check exists because the SYNC redesign created the bug it tests
     * for, and nothing caught it. The subdivision used to live on SYNC,
     * which fm1_params.h lists as unsmoothed for exactly the right reason:
     * every step is a different note value, so there is nothing between two
     * of them to interpolate. Moving the subdivision onto TIME moved that
     * hazard onto a slot whose kind is K_DMS -- a duration, which is the
     * canonical thing to slew.
     *
     * The walk below is what the slew actually does: a one-pole at block
     * rate, shift 3, snapping when the gap is under one whole step. It is
     * reproduced here rather than driven through Drone because the decision
     * is a pure function of (type, slot, d_sync), and because a probe that
     * needed a whole engine to ask a yes/no question would not get written.
     */
    {
        int walked = 0, last = -1, blocks = 0;
        int32_t cur = 20 * 256, tgt = 110 * 256;

        while (cur - tgt > 255 || tgt - cur > 255) {
            cur += (tgt - cur) >> FM1_SLEW_SHIFT;
            if (++blocks > 500) break;
            {
                int d = (int)fm1_sy_from_knob((uint8_t)(cur >> 8));
                if (d != last) { walked++; last = d; }
            }
        }
        printf("\n  10. a synced TIME is applied, not slewed\n");
        printf("    if TIME were slewed, knob 20 -> 110 would cross %d "
               "divisions over %d blocks (%d ms)\n",
               walked, blocks, blocks * 1000 / 172);

        ok("a synced delay's TIME is not smoothed",
           fm1_fx_slot_is_smoothed_live(FX_DELAY, 1u, 1u) == 0,
           "TIME is slewed while synced, so a change walks the divisions");

        ok("the same TIME IS smoothed when the delay runs free",
           fm1_fx_slot_is_smoothed_live(FX_DELAY, 1u, 0u) != 0,
           "sync off must restore the glide -- TIME is a duration again");

        /* The negative control, and the one that matters: slot 1 is TIME on
         * a delay and RATE on a chorus. A rule written for the delay must
         * not reach a chorus that has never heard of d_sync. */
        ok("a chorus keeps its slot-1 glide whatever sync says",
           fm1_fx_slot_is_smoothed_live(FX_CHORUS, 1u, 1u) ==
           fm1_fx_slot_is_smoothed(FX_CHORUS, 1u),
           "the delay's rule leaked onto another type's slot 1");

        ok("no other delay slot changed with sync",
           fm1_fx_slot_is_smoothed_live(FX_DELAY, 0u, 1u) ==
               fm1_fx_slot_is_smoothed(FX_DELAY, 0u) &&
           fm1_fx_slot_is_smoothed_live(FX_DELAY, 2u, 1u) ==
               fm1_fx_slot_is_smoothed(FX_DELAY, 2u),
           "the rule is too wide -- it caught a slot that is still a level");
    }

    /* --- 11. AND IT MUST NOT READ AS MILLISECONDS EITHER ----------------
     *
     * The twin of check 10. A synced TIME does not glide, and it also does
     * not mean what K_DMS means. The panel already knew -- it prints the
     * subdivision -- but the descriptor handed the plugin K_DMS, so the
     * screen read `1/8D` while the plugin beside it read `186 ms` from the
     * same byte.
     *
     * K_SYDIV is banded through fm1_sy_from_knob, which is why the band
     * table is checked here too: thirteen members and not fourteen, because
     * fm1_route.h says OFF "IS NOT REACHABLE HERE, AND MUST NOT BE" on this
     * knob, and a host must not be shown a member no position selects. */
    {
        int i, named = 0, round = 0;
        const uint16_t n = fm1_band_count(K_SYDIV);

        printf("\n  11. a synced TIME reads as a division\n");
        printf("    K_SYDIV publishes %u bands: ", (unsigned)n);
        for (i = 0; i < (int)n; i++) {
            const char *nm = fm1_band_name(K_SYDIV, (uint8_t)i);
            if (nm) named++;
            if (fm1_band_of(K_SYDIV, fm1_band_first(K_SYDIV, (uint8_t)i))
                == (uint8_t)i) round++;
            printf("%s%s", nm ? nm : "?", i + 1 < (int)n ? " " : "\n");
        }

        ok("a synced delay's TIME is published as a subdivision",
           fm1_fx_slot_display_kind(FX_DELAY, 1u, 1u) == (uint8_t)K_SYDIV,
           "the descriptor still calls it K_DMS -- the plugin will show ms");

        ok("the same slot IS milliseconds when the delay runs free",
           fm1_fx_slot_display_kind(FX_DELAY, 1u, 0u) == (uint8_t)K_DMS,
           "sync off must give the duration back");

        ok("OFF is not offered as a division",
           n == (uint16_t)(FM1_SY_N - 1u) && named == (int)n,
           "the host is shown a member no knob position can select");

        ok("every division is reachable from the knob",
           round == (int)n,
           "a band the knob cannot land on, or two that collide");

        /* The negative control again: slot 1 is RATE on a chorus. */
        ok("a chorus's slot 1 is unaffected by d_sync",
           fm1_fx_slot_display_kind(FX_CHORUS, 1u, 1u) ==
           FM1_FX_PKIND[FX_CHORUS][1],
           "the delay's rule leaked onto another type's slot 1");
    }

    printf("\n%d failures\n", fails);
    free(buf);
    return fails != 0;
}
