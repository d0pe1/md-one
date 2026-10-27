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

/* Long enough for T4: the tail has to fall 35 dB inside the window or the
 * fit has nothing to fit, and at the top of the DECAY knob that takes tens
 * of seconds. 30 s at 44.1 kHz is 5.3 MB of int32 and this is host code. */
#define RT_SECS 70

static fx_rack_t r;
static int32_t out_l[SR * RT_SECS];

/* Drive one FX channel for n samples and keep the left output.
 *
 * `burst` is how many samples of 220 Hz tone go in before the silence. 0
 * means a single impulse, which is the right excitation for measuring
 * DENSITY -- it puts all the energy in one place and lets the diffusion be
 * seen.
 *
 * It is the WRONG excitation for measuring a decay time, and that mattered
 * the moment the network went to half rate: 2:1 decimation averages each
 * pair of input samples, so an impulse arrives with half its energy by
 * construction. The tails appeared to shorten by a second and nothing had
 * changed. A burst is what a drone release actually is, and it fills the
 * network to the level it really runs at before the decay starts.
 */
/* Knob values that land on each room -- fm1_fx_room spreads four bands
 * across 0..127, so these are the middles of them. HALL, PLATE and
 * SHIMMER stopped being effect TYPES and became one REVERB with a ROOM
 * slot, so the probe picks a room the way the instrument does. */
#define RVK_ROOM   10
#define RVK_PLATE  45
#define RVK_HALL   75
#define RVK_SHIM  110

static void excite_amp(uint8_t room, uint8_t p1, uint8_t p2, long n,
                       long burst, double amp, uint8_t shim)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];

    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_VERB);
    fx_chan_set_slot_q8(&r.ch[0], 1, (int32_t)room << 8);   /* ROOM  */
    fx_chan_set_slot_q8(&r.ch[0], 2, (int32_t)p1   << 8);   /* DECAY */
    fx_chan_set_slot_q8(&r.ch[0], 3, (int32_t)p2   << 8);   /* DAMP  */
    /* SHIMMER is slot 5, not slot 3 -- slot 3 is DAMP and the dispatcher
     * ignores it in the SHIMMER room, where klp is pinned to FM1_RV_KLPS. */
    fx_chan_set_slot_q8(&r.ch[0], 5, (int32_t)shim << 8);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;

    for (long i = 0; i < n; i++) {
        int32_t ol = 0, orr = 0;
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact;
        if (burst == 0) {
            if (i == 0) { in_l[0] += 20000; in_r[0] += 20000; }
        } else if (i < burst) {
            int32_t s = (int32_t)(amp *
                                  sin(2.0 * M_PI * 220.0 * (double)i / SR));
            in_l[0] += s; in_r[0] += s;
        }
        nact = fx_rack_active(&r, act);
        fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
        r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
        out_l[i] = ol;
    }
}

static void excite(uint8_t room, uint8_t p1, uint8_t p2, long n, long burst)
{ excite_amp(room, p1, p2, n, burst, 26000.0, 64); }

static void impulse(uint8_t room, uint8_t p1, uint8_t p2, long n)
{ excite(room, p1, p2, n, 0); }

static void density(const char *label, uint8_t room, uint8_t p1, uint8_t p2)
{
    const long win = SR / 100;              /* 10 ms */
    long n = SR / 2;                        /* the first half second */

    impulse(room, p1, p2, n);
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

static void envelope(const char *label, uint8_t room,
                     uint8_t p1, uint8_t p2, double secs)
{
    long n = (long)(secs * SR);
    long step = n / 12;
    long burst = SR / 2;                /* half a second of tone, then release */

    excite(room, p1, p2, n, burst);
    printf("\n  %s -- mean |L| per %.2f s, after a 0.5 s burst\n    ",
           label, secs / 12.0);
    for (long w = 0; w + step <= n; w += step) {
        double s = 0.0;
        for (long i = w; i < w + step; i++) s += fabs((double)out_l[i]);
        printf("%6.1f ", s / (double)step);
    }
    printf("\n");
}

/* --- RT60, properly ------------------------------------------------------
 *
 * envelope() above prints twelve numbers and lets a human squint at them.
 * That is how gap 6 in docs/dsp/REVERB.md came to say "the arithmetic does
 * not obviously agree with the probe": nothing here ever produced a TIME,
 * so nothing could be compared with the 59 s the loop gain predicts.
 *
 * This is REVERB.md T4. Schroeder backward integration of the post-burst
 * tail, a least-squares line through the decibel curve between -5 and -35 dB
 * of its own start, and RT60 = 60 / slope. T30 doubled, not a measurement to
 * -60 dB: the bottom of this tail is quantisation in fx_rv_pack and fitting
 * into it measures the packer, not the room.
 *
 * Two fits are reported, T20 (-5..-25) and T30 (-5..-35), because the
 * interesting question is whether the tail IS a straight line in dB. If the
 * loop were a pure gain it would be, and T20 would equal T30. Where they
 * part company the decay has two rates in it, and r2 says how badly.
 */
typedef struct { double t20, t30, r2, floor_db; int ok; } rt_t;

/* Least squares of the Schroeder curve over [lo_db, hi_db], returning the
 * RT60 the slope implies. `e` is the backward-integrated energy in dB
 * relative to its own first sample. */
static double rt_fit(const double *e, long n, double lo, double hi, double *r2)
{
    double sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0, cnt = 0, b, num, den;
    long i;
    for (i = 0; i < n; i++) {
        double y = e[i], x;
        if (y > lo || y < hi) continue;
        x = (double)i / (double)SR;
        sx += x; sy += y; sxx += x * x; sxy += x * y; syy += y * y; cnt += 1.0;
    }
    if (cnt < 100.0) { if (r2) *r2 = 0.0; return -1.0; }
    den = cnt * sxx - sx * sx;
    if (den <= 0.0) { if (r2) *r2 = 0.0; return -1.0; }
    b = (cnt * sxy - sx * sy) / den;            /* slope, dB per second */
    num = cnt * sxy - sx * sy;
    if (r2) {
        double d2 = (cnt * sxx - sx * sx) * (cnt * syy - sy * sy);
        *r2 = d2 > 0.0 ? (num * num) / d2 : 0.0;
    }
    if (b >= -1e-9) return -1.0;
    return -60.0 / b;
}

static rt_t rt60(uint8_t room, uint8_t decay, uint8_t damp, uint8_t shim,
                 double amp)
{
    static double e[SR * RT_SECS];
    const long burst = SR / 2;                  /* T4: 500 ms of 220 Hz */
    const long n = (long)SR * RT_SECS;
    long i, m;
    double tot = 0.0, e0, peak = 0.0;
    rt_t out;

    excite_amp(room, decay, damp, n, burst, amp, shim);

    /* The tail starts where the burst stops. */
    m = n - burst;
    for (i = n - 1; i >= burst; i--) {
        double v = (double)out_l[i];
        double a = v < 0 ? -v : v;
        if (a > peak) peak = a;
        tot += v * v;
        e[i - burst] = tot;                     /* backward integral */
    }
    e0 = e[0];
    out.ok = 0; out.t20 = out.t30 = -1.0; out.r2 = 0.0;
    out.floor_db = e0 > 0.0 ? 20.0 * log10(peak / 32767.0 + 1e-12) : -999.0;
    if (e0 <= 0.0) return out;
    for (i = 0; i < m; i++) e[i] = 10.0 * log10(e[i] / e0 + 1e-30);

    out.t20 = rt_fit(e, m, -5.0, -25.0, 0);
    out.t30 = rt_fit(e, m, -5.0, -35.0, &out.r2);

    /* THE TRUNCATION GUARD. A backward integral over a FINITE window runs
     * to zero at the end of it whatever the tail is doing, so a curve that
     * has not already fallen 35 dB by the time the window is half gone is
     * measuring the end of the buffer rather than the end of the tail. */
    for (i = 0; i < m; i++) if (e[i] <= -35.0) break;
    out.ok = (out.t30 > 0.0) && (i < m / 2);
    return out;
}

/* ATTACK: the wet envelope over the first 50 ms after a short burst.
 *
 * The control exists so the tank is excited at four moments spread over the
 * window instead of once, which makes the reverb bloom.  A level ramp would
 * move the peak later too, and sound quite different -- it would fade down
 * the part that should already be ringing -- so what is printed here is the
 * envelope's shape, not just its time to peak. */
static void attack(const char *label, uint8_t atk)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    int32_t env[10], peak = 0;
    long n = SR / 4, i, peak_at = 0;

    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_VERB);                 /* type first */
    fx_chan_set_slot_q8(&r.ch[0], 1, (int32_t)RVK_HALL << 8);
    fx_chan_set_slot_q8(&r.ch[0], 2, 100 << 8);          /* DECAY */
    fx_chan_set_slot_q8(&r.ch[0], 3, 0);                 /* DAMP off */
    fx_chan_set_slot_q8(&r.ch[0], 7, (int32_t)atk << 8); /* ATTACK */
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    for (uint32_t k = 0; k < FM1_FX_CHANS; k++) in_l[k] = in_r[k] = 0;
    for (i = 0; i < 10; i++) env[i] = 0;

    for (i = 0; i < n; i++) {
        int32_t ol = 0, orr = 0, a;
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact;
        long b;
        if (i < SR / 400) { in_l[0] = 30000; in_r[0] = 30000; }  /* 2.5 ms */
        nact = fx_rack_active(&r, act);
        fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
        r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
        in_l[0] = in_r[0] = 0;
        a = ol < 0 ? -ol : ol;
        if (a > peak) { peak = a; peak_at = i; }
        b = i / (SR / 200);                              /* 5 ms buckets */
        if (b < 10 && a > env[b]) env[b] = a;
    }
    printf("  %s: peak at %2ld ms   envelope 0-50 ms:", label,
           peak_at * 1000 / SR);
    for (i = 0; i < 10; i++)
        printf(" %3ld", (long)(peak ? env[i] * 100L / peak : 0));
    printf("  (%% of peak)\n");
}

/* THE WET LEVEL ACROSS THE DECAY KNOB, in dB against the dry.
 *
 * level() below only ever asked at DECAY 100, and the input gains were
 * chosen from it -- so all four rooms land near unity THERE and nothing
 * said what happens anywhere else. The makeup is entirely the tank's own
 * recirculation, and a loop that recirculates less settles lower, so a
 * shorter decay must be quieter. HOW MUCH quieter is the question this
 * answers, because at 100% wet the player hears the wet and nothing else.
 */
static double wet_db_at(uint8_t room, uint8_t decay, uint8_t p2, double amp)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    double sq = 0.0;
    long n = SR * 3, i;

    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_VERB);
    fx_chan_set_slot_q8(&r.ch[0], 1, (int32_t)room  << 8);
    fx_chan_set_slot_q8(&r.ch[0], 2, (int32_t)decay << 8);
    fx_chan_set_slot_q8(&r.ch[0], 3, (int32_t)p2    << 8);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    for (uint32_t k = 0; k < FM1_FX_CHANS; k++) in_l[k] = in_r[k] = 0;

    for (i = 0; i < n; i++) {
        int32_t ol = 0, orr = 0;
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact;
        int32_t s = (int32_t)(32000.0 * amp
                              * sin(2.0 * M_PI * 220.0 * (double)i / SR));
        in_l[0] += s; in_r[0] += s;
        nact = fx_rack_active(&r, act);
        fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
        r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
        if (i > SR) sq += (double)ol * (double)ol;
    }
    {
        double rms = sqrt(sq / (double)(n - SR));
        return 20.0 * log10(rms / (32000.0 * amp / 1.4142) + 1e-9);
    }
}

static double wet_db(uint8_t room, uint8_t decay, uint8_t p2)
{ return wet_db_at(room, decay, p2, 1.0); }

/* WHERE DOES THE LOW END COME FROM?
 *
 * Fed a tone at 2 kHz, a linear reverb cannot put energy below it: there is
 * nothing down there to reverberate. Anything this finds under 200 Hz was
 * MADE, and the two ways a tank makes it are a bias that recirculates (the
 * damping filter passes DC at unity, so a half-LSB of it comes back
 * multiplied by 1/(1-krt) -- fifty times over at DECAY 127) and arithmetic
 * that wraps.
 *
 * Measured against the tail's own level, not absolutely, because a quiet
 * reverb with a quiet rumble is still a reverb with a rumble.
 */
static void lowend(void)
{
    static const struct { const char *n; uint8_t room, p2; } R[] = {
        { "ROOM   ", RVK_ROOM,  40 },
        { "PLATE  ", RVK_PLATE, 40 },
        { "HALL   ", RVK_HALL,  40 },
        { "SHIMMER", RVK_SHIM,  0  },
    };
    static const uint8_t D[] = { 40, 100, 127 };
    uint32_t ri, di;

    printf("\n\nLow end from two tones at 2.0 and 2.3 kHz -- none can be real.\n");
    printf("DC and sub-400 Hz energy (the 300 Hz difference product), dB below the reverb's own output.\n");
    printf("              DECAY        DC    <200Hz\n");

    for (ri = 0; ri < 4u; ri++)
        for (di = 0; di < 3u; di++) {
            int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
            double sum = 0.0, sq = 0.0, lsq = 0.0, z1 = 0, z2 = 0, z3 = 0;
            long n = SR * 4, i;

            fx_rack_init(&r);
            fx_chan_set_type(&r.ch[0], FX_VERB);
            fx_chan_set_slot_q8(&r.ch[0], 1, (int32_t)R[ri].room << 8);
            fx_chan_set_slot_q8(&r.ch[0], 2, (int32_t)D[di] << 8);
            fx_chan_set_slot_q8(&r.ch[0], 3, (int32_t)R[ri].p2 << 8);
            fx_chan_set_dest(&r.ch[0], DEST_OUT);
            for (uint32_t k = 0; k < FM1_FX_CHANS; k++) in_l[k] = in_r[k] = 0;

            for (i = 0; i < n; i++) {
                int32_t ol = 0, orr = 0;
                uint8_t act[FM1_FX_CHANS];
                uint32_t nact;
                double lp;
                /* TWO TONES, 2.0 and 2.3 kHz. One sine saturating makes
                 * odd harmonics, which are all ABOVE it and tell you
                 * nothing about low end. Two tones make SUM AND DIFFERENCE
                 * products, and the difference of these two is 300 Hz --
                 * so anything non-linear in the tank shows up exactly where
                 * the complaint is. A real voice is at least this rich. */
                int32_t s = (int32_t)(15000.0
                            * sin(2.0 * M_PI * 2000.0 * (double)i / SR)
                          + 15000.0
                            * sin(2.0 * M_PI * 2300.0 * (double)i / SR));
                in_l[0] += s; in_r[0] += s;
                nact = fx_rack_active(&r, act);
                fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
                r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
                if (i <= SR) continue;              /* let it fill */
                /* Three one-poles at 200 Hz: about 18 dB an octave down,
                 * enough that 2 kHz contributes nothing to the figure. */
                { const double a = 2.0 * M_PI * 400.0 / SR;
                  z1 += a * ((double)ol - z1);
                  z2 += a * (z1 - z2);
                  z3 += a * (z2 - z3);
                  lp = z3; }
                sum += (double)ol;
                sq  += (double)ol * (double)ol;
                lsq += lp * lp;
            }
            {
                double m = (double)(n - SR);
                double rms = sqrt(sq / m), dc = sum / m, lrms = sqrt(lsq / m);
                if (di == 0) printf("    %s   ", R[ri].n);
                else         printf("                 ");
                printf("%3d   %7.1f   %7.1f\n", D[di],
                       20.0 * log10(fabs(dc) / (rms + 1e-9) + 1e-12),
                       20.0 * log10(lrms / (rms + 1e-9) + 1e-12));
            }
        }
}

/* IS IT REVERBERATING OR IS IT CLIPPING?
 *
 * A tail whose level does not move when DECAY does has stopped being a
 * decay and started being a limiter. The test is to ask the same question
 * twenty decibels quieter: a linear reverb answers the same in dB-relative
 * terms, and one that is railing answers quite differently, because the
 * quiet version has room to ring and the loud one does not. */
static void headroom(void)
{
    static const struct { const char *n; uint8_t room, p2; } R[] = {
        { "ROOM   ", RVK_ROOM,  40 },
        { "PLATE  ", RVK_PLATE, 40 },
        { "HALL   ", RVK_HALL,  40 },
        { "SHIMMER", RVK_SHIM,  0  },
    };
    uint32_t i;
    printf("\n\nThe same measurement 20 dB down. A reverb that is merely\n"
           "loud reads the same; one that is clipping reads higher quiet.\n");
    printf("              DECAY 20 full / -20dB      DECAY 127 full / -20dB\n");
    for (i = 0; i < 4u; i++)
        printf("    %s      %6.1f %6.1f            %6.1f %6.1f\n", R[i].n,
               wet_db_at(R[i].room, 20, R[i].p2, 1.0),
               wet_db_at(R[i].room, 20, R[i].p2, 0.1),
               wet_db_at(R[i].room, 127, R[i].p2, 1.0),
               wet_db_at(R[i].room, 127, R[i].p2, 0.1));
}

/* WHAT THE LOOP GAIN SAYS THE TAIL SHOULD BE.
 *
 * REVERB.md 5.6 compares against this number and the probe never printed
 * it, so the measurement and the prediction were never on the same line and
 * the gap between them -- which was the packer's truncation -- could only
 * be worked out by hand.
 *
 * The tank is a figure of eight, so a signal is back where it started only
 * after BOTH halves, and the round trip is
 *
 *     d1a + d1b + del1  +  d2a + d2b + TAP2 of del2
 *
 * -- del2's TAP and not its length, because the tap is the delay the loop
 * actually sees. At half rate that is n/22050 seconds, a round trip
 * multiplies by krt twice, and RT60 is 60 / (-40 log10 krt) round trips.
 * HALL at DECAY 127: 7,657 samples is 347 ms, krt is 0.97998, 0.3513 dB a
 * lap, 59.3 s -- the figure REVERB.md quotes.
 *
 * IT IS A LOWER BOUND, not an equality, and the room that shows it is
 * PLATE: it reads 13-15% LONGER than this at every setting of the knob
 * including DECAY 20, where the tail is one second and quantisation cannot
 * be the reason. An allpass is not a delay of its own length -- its group
 * delay at low frequency is L(1+g)/(1-g), which at the plate's denser
 * FM1_RV_KAPP is 5.7L against the hall's 4.3L -- and the excitation here is
 * 220 Hz, which is low. So read the COLUMN as a reference the gap is
 * measured against, and read each room's gap against its own value at
 * DECAY 20, where nothing but geometry is in it.
 *
 * It is not a prediction for SHIMMER at all: that room's loop gain is not
 * krt^2, because the octave shifter sits in the loop tap with its own
 * crossfade loss and makeup and its damping is pinned to FM1_RV_KLPS. The
 * column is printed for it as the thing it is not. */
static double rt60_pred(uint8_t roomknob, uint8_t decay)
{
    uint32_t room = fm1_fx_room(roomknob);
    uint32_t g = room == RV_ROOM ? RV_G_ROOM
               : room == RV_HALL ? RV_G_HALL : RV_G_PLATE;
    uint32_t n = (uint32_t)FX_RV_L[g][RV_D1A] + FX_RV_L[g][RV_D1B]
               + FX_RV_L[g][RV_DEL1] + FX_RV_L[g][RV_D2A]
               + FX_RV_L[g][RV_D2B] + FX_RV_TAP2[g];
    double krt = (double)fm1_rv_krt(decay) / 4096.0;
    double per_lap = -40.0 * log10(krt);            /* dB per round trip */
    double t_lap = (double)n / ((double)SR / 2.0);  /* the network is half rate */

    return per_lap > 0.0 ? 60.0 / per_lap * t_lap : -1.0;
}

/* REVERB.md T4 across every room and the whole DECAY knob, plus what the
 * loop gain predicts, plus the number the display is going to print. */
static void rt60_sweep(void)
{
    static const uint8_t D[] = { 20, 40, 60, 80, 100, 127 };
    static const struct { const char *n; uint8_t room, shim; } R[] = {
        { "ROOM   ", RVK_ROOM,  0  },
        { "PLATE  ", RVK_PLATE, 0  },
        { "HALL   ", RVK_HALL,  0  },
        { "SHIMMER", RVK_SHIM,  64 },
    };
    uint32_t i, j;

    printf("\n\nT4 -- RT60 by Schroeder backward integration, DAMP 0,\n"
           "500 ms of 220 Hz at -6 dBFS then silence. T30 is the figure;\n"
           "T20 beside it says whether the tail is one straight line.\n"
           "`pred` is what the loop gain alone says and `vs` is T30 against\n"
           "it -- that gap was the packer's truncation. REVERB.md 5.6 has\n"
           "what it used to be, and why PLATE's own offset is not it.\n");
    printf("              DECAY     T30     T20      r2     pred     vs"
           "   printed    err\n");
    for (i = 0; i < sizeof R / sizeof R[0]; i++)
        for (j = 0; j < sizeof D / sizeof D[0]; j++) {
            rt_t a = rt60(R[i].room, D[j], 0, R[i].shim, 16400.0);
            uint32_t room = fm1_fx_room(R[i].room);
            uint32_t cs   = fm1_rv_rt60_cs((uint8_t)room, D[j]);
            double shown  = (double)cs / 100.0;
            double pred   = rt60_pred(R[i].room, D[j]);
            if (j == 0) printf("    %s   ", R[i].n);
            else        printf("                 ");
            printf("%3d  ", D[j]);
            if (a.ok) printf("%6.2f  %6.2f  %6.4f", a.t30, a.t20, a.r2);
            else      printf("  >win  %6.2f  %6.4f", a.t20, a.r2);
            printf("  %7.2f", pred);
            if (a.ok && pred > 0.0) printf(" %+5.0f%%",
                                           100.0 * (a.t30 - pred) / pred);
            else                    printf("     --");
            printf("   %6.2f", shown);
            if (a.ok) printf("  %+6.1f%%\n", 100.0 * (shown - a.t30) / a.t30);
            else      printf("       --\n");
        }
}

/* Is the decay rate level-dependent? This is the measurement that found the
 * fault and it is the one that has to stay.
 *
 * fx_rv_pack truncated TOWARD ZERO, so every line write lost up to one LSB
 * of MAGNITUDE -- a fixed number of LSBs per lap and therefore a GROWING
 * fraction as the tail falls. A decay set by a loop gain cannot do that, so
 * the same room coming back SHORTER when excited 20 dB quieter is the
 * proof. It read HALL 45.46 s against 26.08 and PLATE 27.06 against 10.49.
 *
 * fx_rv_packe and fx_rv_mule now carry each quantiser's residue into the
 * next value through the same point, so the error is differentiated and its
 * running sum is bounded rather than accumulating. The two columns must
 * CONVERGE. They do not meet: 20 dB down, the fit's -35 dB point is 20 dB
 * nearer the line's own 1-LSB floor, and no rounding rule moves that. If
 * they ever part FURTHER, something in the loop has gone back to dropping
 * its fraction on the floor. */
static void rt60_level(void)
{
    static const struct { const char *n; uint8_t room, shim; } R[] = {
        { "ROOM   ", RVK_ROOM,  0  },
        { "PLATE  ", RVK_PLATE, 0  },
        { "HALL   ", RVK_HALL,  0  },
        { "SHIMMER", RVK_SHIM,  64 },
    };
    uint32_t i;
    printf("\n\nThe same T30 taken from a burst 20 dB down. A decay set by\n"
           "the loop gain reads the same; one set by the packer's truncation\n"
           "reads SHORTER quiet, because the lost LSB is a bigger fraction.\n");
    printf("              DECAY 60  loud / -20dB     DECAY 127 loud / -20dB\n");
    for (i = 0; i < sizeof R / sizeof R[0]; i++) {
        rt_t a = rt60(R[i].room, 60,  0, R[i].shim, 16400.0);
        rt_t b = rt60(R[i].room, 60,  0, R[i].shim, 1640.0);
        rt_t c = rt60(R[i].room, 127, 0, R[i].shim, 16400.0);
        rt_t d = rt60(R[i].room, 127, 0, R[i].shim, 1640.0);
        printf("    %s       %6.2f %6.2f           %6.2f %6.2f\n", R[i].n,
               a.t30, b.t30, c.t30, d.t30);
    }
}

/* THE TABLE THE SCREEN PRINTS FROM, regenerated.
 *
 * FM1_RV_RT60CS in fm1_route.h is these numbers and nothing else, so this is
 * its generator in the same sense scripts/gen_rv_dcomp.py is FM1_RV_DCOMP's
 * -- paste the rows. Seventeen anchors, every eighth knob step plus the top,
 * because the curve moves at most 38% between adjacent anchors and linear
 * interpolation across that costs under 1.5%.
 *
 * A trailing '!' is the truncation guard firing: the tail did not fall 35 dB
 * inside RT_SECS and the figure beside it is measuring the end of the buffer.
 * Raise RT_SECS rather than writing the number down. */
static void rt60_cal(void)
{
    static const struct { const char *n; uint8_t room, shim; } R[] = {
        { "ROOM   ", RVK_ROOM,  0  },
        { "PLATE  ", RVK_PLATE, 0  },
        { "HALL   ", RVK_HALL,  0  },
        { "SHIMMER", RVK_SHIM,  64 },
    };
    uint32_t i, k;
    printf("\n\nFM1_RV_RT60CS, regenerated: RT60 in CENTISECONDS at knob\n"
           "0, 8, 16 ... 120, 127, per room. Paste into fm1_route.h.\n");
    for (i = 0; i < 4u; i++) {
        printf("    /* %s */ {", R[i].n);
        for (k = 0; k <= 16u; k++) {
            uint8_t p = (uint8_t)(k == 16u ? 127u : k * 8u);
            rt_t a = rt60(R[i].room, p, 0, R[i].shim, 16400.0);
            printf("%s%5.0f%s", k ? "," : "", a.t30 * 100.0, a.ok ? "" : "!");
        }
        printf(" },\n");
    }
}

static void level_sweep(void)
{
    static const uint8_t D[] = { 20, 40, 60, 80, 100, 127 };
    static const struct { const char *n; uint8_t room, p2; } R[] = {
        { "ROOM   ", RVK_ROOM,  40 },
        { "PLATE  ", RVK_PLATE, 40 },
        { "HALL   ", RVK_HALL,  40 },
        { "SHIMMER", RVK_SHIM,  0  },
    };
    uint32_t i, j;

    printf("\n\nWet level at MIX 100%%, dB against the dry, across DECAY.\n");
    printf("              DECAY");
    for (j = 0; j < sizeof D / sizeof D[0]; j++) printf(" %6d", D[j]);
    printf("\n");
    for (i = 0; i < sizeof R / sizeof R[0]; i++) {
        printf("    %s       ", R[i].n);
        for (j = 0; j < sizeof D / sizeof D[0]; j++)
            printf(" %6.1f", wet_db(R[i].room, D[j], R[i].p2));
        printf("\n");
    }
}

/* Wet against dry, driven continuously: a reverb whose wet is hotter than
 * its dry cannot be balanced with the MIX knob. */
static void level(const char *label, uint8_t room, uint8_t p1, uint8_t p2)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    int32_t peak = 0;
    double sq = 0.0;
    long n = SR * 4;

    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_VERB);
    fx_chan_set_slot_q8(&r.ch[0], 1, (int32_t)room << 8);   /* ROOM  */
    fx_chan_set_slot_q8(&r.ch[0], 2, (int32_t)p1   << 8);   /* DECAY */
    fx_chan_set_slot_q8(&r.ch[0], 3, (int32_t)p2   << 8);   /* DAMP or SHIMMER */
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
        printf("\n  %s continuous 220 Hz at 1.0, P1 %d P2 %d:\n", label, p1, p2);
        printf("    wet peak %d (%.2fx dry), wet rms %.0f (%.2fx dry)\n",
               peak, peak / 32000.0, rms, rms / (32000.0 / 1.4142));
    }
}

/* What the octave-up shifter actually does to the level.
 *
 * Two taps half a buffer apart read the same signal at different phases, so
 * across the crossfade they partly cancel. The makeup gain in fm1_rack.h is
 * set from THIS number rather than from the theory, and deliberately under
 * it: the shifted tap sits inside the reverb loop, so over-correcting turns
 * a decay into a runaway.
 */
static void shifter_gain(void)
{
    static fx_chan_t ch;
    double in_sq = 0.0, out_sq = 0.0;
    long n = SR * 4;

    fx_chan_init(&ch);
    fx_chan_set_type(&ch, FX_VERB);
    fx_chan_set_slot_q8(&ch, 1, (int32_t)RVK_SHIM << 8);   /* ROOM = SHIMMER */

    for (long i = 0; i < n; i++) {
        int32_t s = (int32_t)(16000.0 * sin(2.0 * M_PI * 220.0 * (double)i / SR));
        int32_t o = fx_sh_tick(&ch, s << 4);     /* Q4 in, Q4 out */
        if (i < SR) continue;                    /* let the buffer fill */
        in_sq  += (double)s * (double)s;
        out_sq += (double)(o >> 4) * (double)(o >> 4);
    }
    printf("\n\nPitch shifter, 220 Hz in, octave out:\n");
    printf("  rms out / rms in = %.3f  (makeup in fm1_rack.h must stay under "
           "1/this)\n", sqrt(out_sq / in_sq));
}

/* Does the half-rate network fold high input content down into the tail?
 *
 * The decimator is a two-tap mean, which is only 3 dB down at 11 kHz, so
 * anything above that aliases about 22.05 kHz: a 15 kHz input comes back
 * as 7.05 kHz, which is nothing like inaudible. This is the one real risk
 * of running the network at half rate and the one thing a decay or density
 * measurement would never show.
 *
 * Measured as the wet output's zero-crossing rate. A tail that is really
 * made of the input frequency crosses at about 2f; one made of an alias
 * crosses at about 2(22050 - f). The two answers are far apart and need no
 * FFT to tell apart.
 */
static void alias(double hz)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    long n = SR * 2, counted = 0;
    double sq = 0.0, lp_sq = 0.0;
    /* Four one-poles at 8 kHz, in double because this is host-only code.
     * Anything an input above 11 kHz puts through THIS is an alias: the
     * genuine signal cannot be down here. */
    double lp[4] = { 0, 0, 0, 0 };
    const double a = 1.0 - exp(-2.0 * M_PI * 8000.0 / SR);

    fx_rack_init(&r);
    fx_chan_set_p1(&r.ch[0], 110);
    fx_chan_set_p2(&r.ch[0], 0);            /* no damping: worst case */
    fx_chan_set_type(&r.ch[0], FX_VERB);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;

    for (long i = 0; i < n; i++) {
        int32_t ol = 0, orr = 0;
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact;
        int32_t s = (int32_t)(26000.0 * sin(2.0 * M_PI * hz * (double)i / SR));
        in_l[0] += s; in_r[0] += s;
        nact = fx_rack_active(&r, act);
        fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
        r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
        {
            double x = (double)ol;
            int k;
            for (k = 0; k < 4; k++) { lp[k] += a * (x - lp[k]); x = lp[k]; }
            if (i > SR / 2) {               /* once the network has filled */
                sq    += (double)ol * (double)ol;
                lp_sq += x * x;
                counted++;
            }
        }
    }
    {
        double rms = sqrt(sq / (double)counted);
        double low = sqrt(lp_sq / (double)counted);
        printf("  %6.0f Hz in -> wet rms %7.0f, of which below 8 kHz %7.0f "
               "(%5.1f%%)%s\n", hz, rms, low, 100.0 * low / (rms > 1 ? rms : 1),
               hz > 11025.0 ? "   <- all of this is alias" : "");
    }
}

int main(void)
{
    shifter_gain();

    printf("\n\nAliasing: the network runs at half rate, so what does a\n"
           "high input fold down to? DAMP 0, which is the worst case.\n");
    alias(1000.0);
    alias(5000.0);
    alias(9000.0);
    alias(15000.0);
    alias(19000.0);
    printf("\nREVERB -- echo density in the first half second.\n");
    printf("Crest near 3.5 is noise (dense). 8 and up is separate echoes.\n");

    density("ROOM    DECAY 100, DAMP 0",  RVK_ROOM,  100, 0);
    density("PLATE   DECAY 100, DAMP 0",  RVK_PLATE, 100, 0);
    density("HALL    DECAY 100, DAMP 0",  RVK_HALL,  100, 0);
    density("SHIMMER DECAY 100, SHIM 80", RVK_SHIM,  100, 80);

    printf("\n\nDecay envelopes.\n");
    envelope("HALL    DECAY  10",          RVK_HALL,  10,  0,   3.0);
    envelope("HALL    DECAY  64",          RVK_HALL,  64,  0,   6.0);
    envelope("HALL    DECAY 127",          RVK_HALL,  127, 0,  12.0);
    envelope("HALL    DECAY 127, DAMP100", RVK_HALL,  127, 100, 12.0);
    envelope("PLATE   DECAY  64",          RVK_PLATE, 64,  0,   6.0);
    envelope("PLATE   DECAY 127",          RVK_PLATE, 127, 0,  12.0);
    envelope("SHIMMER DECAY 100, SHIM  0", RVK_SHIM, 100, 0,  12.0);
    envelope("SHIMMER DECAY 100, SHIM 80", RVK_SHIM, 100, 80, 12.0);
    envelope("SHIMMER DECAY 127, SHIM127", RVK_SHIM, 127, 127, 12.0);

    printf("\n\nAttack.\n");
    attack("ATTACK   0", 0);
    attack("ATTACK  64", 64);
    attack("ATTACK 127", 127);

    rt60_cal();
    rt60_sweep();
    rt60_level();
    level_sweep();
    headroom();
    lowend();

    printf("\n\nLevel.\n");
    level("ROOM   ", RVK_ROOM,  100, 40);
    level("HALL   ", RVK_HALL,  100, 40);
    level("PLATE  ", RVK_PLATE, 100, 40);
    level("SHIMMER", RVK_SHIM, 127, 127);
    printf("\n");
    return 0;
}
