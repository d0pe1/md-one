/* SPDX-License-Identifier: MIT
 *
 * The saw probe: one pass, forty-odd frequencies, an exactly known reference.
 *
 * Everything else in host/ measures a block by feeding it ONE sine at a time
 * and sweeping. That works and it is slow, and worse, it only ever looks
 * where you remembered to point it -- filter_resp.cc has a comment admitting
 * exactly that: its RMS test sat at +0.1 dB while the filter ate the top of
 * the band, because a 110 Hz naive saw's RMS is all fundamental.
 *
 * An IDEAL sawtooth is the one signal that fixes this. Harmonic n sits at
 * amplitude 1/n with a phase we chose, so the source spectrum is not
 * estimated, it is KNOWN. Push it through a block, read the amplitude back
 * out at each n*f0, and the ratio IS the block's gain there -- forty-five
 * points of a transfer function from a single run.
 *
 * Three things make the number trustworthy rather than merely plausible:
 *
 *   1. ADDITIVE generation. A naive ramp aliases: every partial above
 *      Nyquist folds back down and lands ON the harmonics we are trying to
 *      read, so the "source" would carry an error of unknown size at exactly
 *      the bins we care about. Summing sines up to 0.45*fs cannot alias.
 *      The source is exact by construction.
 *
 *   2. An INTEGER number of periods in the analysis window, with f0 nudged
 *      to the nearest frequency that makes it so. Each harmonic then falls
 *      dead centre in a DFT bin and there is zero spectral leakage -- no
 *      window, no correction factor, no apology.
 *
 *   3. A SETTLING run first. The block sees the whole periodic signal twice
 *      and is measured on the third pass, so what is read is steady state
 *      rather than start-up transient.
 *
 * And then the harness measures ITSELF through a pass-through block, where
 * the answer has to be 0.00 dB at every single harmonic. A measurement tool
 * nobody has pointed at a known-flat path is just a number generator.
 *
 * Host-only: double and libm are fine here. The integer-only rule is for the
 * engine, and the engine is what we are pointing this AT.
 */
#include "../engine/fm1_filter.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>

using namespace fm1;

#define SAW_SR       44100.0
#define SAW_NYQ_FRAC 0.45      /* highest harmonic we keep, as a fraction of fs */
#define SAW_MAX_H    1024
#define SAW_TARGET_N 65536     /* analysis window, rounded to whole periods */
#define SAW_SETTLE   2         /* full passes discarded before measuring */

/* ---------------------------------------------------------------------------
 * The reusable part. Anything with a one-sample-in, one-sample-out shape can
 * be measured by wrapping it in one of these.
 *
 * x and the return are in normalised units: the probe hands the block a saw
 * of peak amplitude 1.0 and expects the block's output in the same scale.
 * An integer block's adapter multiplies on the way in and divides on the way
 * out -- see lp_tick() below for the three-line pattern.
 */
typedef double (*saw_block_fn)(double x, void *ctx);

struct saw_result {
    double f0;                     /* the f0 ACTUALLY used (see note below) */
    int    n;                      /* harmonics measured */
    long   win;                    /* analysis window, samples */
    long   periods;                /* whole periods in that window */
    double hz    [SAW_MAX_H];      /* n * f0 */
    double expect[SAW_MAX_H];      /* 1/n, scaled -- what went IN */
    double meas  [SAW_MAX_H];      /* what came OUT */
    double db    [SAW_MAX_H];      /* 20*log10(meas/expect) = the block's gain */
};

/* Amplitude of one DFT bin, Goertzel. k must be an integer bin index, which
 * is the whole reason the window is a whole number of periods: harmonic n
 * then lands on bin n*periods with nothing spilling into its neighbours. */
static double goertzel(const double *x, long n, long k)
{
    double w  = 2.0 * M_PI * (double)k / (double)n;
    double cw = cos(w), sw = sin(w), c = 2.0 * cw;
    double s1 = 0.0, s2 = 0.0;

    for (long i = 0; i < n; i++) {
        double s0 = x[i] + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    double re = s1 - s2 * cw;
    double im = s2 * sw;
    /* 2/N turns a two-sided DFT magnitude back into the amplitude of the
     * real sinusoid that produced it. */
    return 2.0 * sqrt(re * re + im * im) / (double)n;
}

/* Measure a block's gain at every harmonic of a saw.
 *
 * f0 is a REQUEST, not a promise: it is moved to the nearest frequency whose
 * period divides the analysis window a whole number of times, because
 * leakage-free beats nominally-round. The shift is a fraction of a percent
 * and r.f0 reports what was really used.
 *
 * Returns the number of harmonics measured, or 0 if it could not run.
 */
static int saw_response_full(double f0, saw_block_fn fn, void *ctx,
                             struct saw_result *r)
{
    if (f0 <= 0.0 || !fn || !r) return 0;

    /* Whole periods in the window, and the exact f0 that implies. */
    long periods = lround((double)SAW_TARGET_N * f0 / SAW_SR);
    if (periods < 1) periods = 1;
    long win = lround((double)periods * SAW_SR / f0);
    if (win < 16) return 0;
    double f0e = SAW_SR * (double)periods / (double)win;

    int nh = (int)floor(SAW_NYQ_FRAC * SAW_SR / f0e);
    if (nh < 1) return 0;
    if (nh > SAW_MAX_H) nh = SAW_MAX_H;
    /* Belt and braces: the top harmonic must still be a real bin. */
    while (nh > 1 && (long)nh * periods >= win / 2) nh--;

    double *src = (double *)malloc((size_t)win * sizeof(double));
    double *out = (double *)malloc((size_t)win * sizeof(double));
    if (!src || !out) { free(src); free(out); return 0; }

    /* ADDITIVE saw: sum of sin(2*pi*n*f0*t)/n. No aliasing to be mistaken
     * for the block's own behaviour. */
    double pk = 0.0;
    for (long i = 0; i < win; i++) {
        double t = (double)i / SAW_SR, s = 0.0;
        for (int n = 1; n <= nh; n++)
            s += sin(2.0 * M_PI * (double)n * f0e * t) / (double)n;
        src[i] = s;
        double a = fabs(s);
        if (a > pk) pk = a;
    }
    /* Normalise to peak 1.0 so integer blocks get predictable headroom. The
     * scale is exact, so harmonic n went in at exactly g/n. */
    double g = (pk > 0.0) ? 1.0 / pk : 1.0;
    for (long i = 0; i < win; i++) src[i] *= g;

    /* Settle, then measure. The signal is periodic over the window, so
     * replaying it is a seamless continuation -- no discontinuity at the
     * seam to ring the block being measured. */
    for (int pass = 0; pass < SAW_SETTLE; pass++)
        for (long i = 0; i < win; i++) (void)fn(src[i], ctx);
    for (long i = 0; i < win; i++) out[i] = fn(src[i], ctx);

    r->f0 = f0e;
    r->n = nh;
    r->win = win;
    r->periods = periods;
    for (int n = 1; n <= nh; n++) {
        double e = g / (double)n;
        double m = goertzel(out, win, (long)n * periods);
        r->hz[n - 1]     = (double)n * f0e;
        r->expect[n - 1] = e;
        r->meas[n - 1]   = m;
        r->db[n - 1]     = 20.0 * log10((m + 1e-18) / e);
    }

    free(src);
    free(out);
    return nh;
}

/* The short form named in the brief: gains only. */
static int saw_response(double f0, saw_block_fn fn, void *ctx,
                        double *out_db, int *n_harmonics)
{
    static struct saw_result r;          /* 32 KiB; not worth a malloc */
    int n = saw_response_full(f0, fn, ctx, &r);
    for (int i = 0; i < n; i++) out_db[i] = r.db[i];
    if (n_harmonics) *n_harmonics = n;
    return n;
}

/* --- reporting ------------------------------------------------------------ */

static void table(const char *what, const struct saw_result *r)
{
    printf("\n%s\n", what);
    printf("  f0 %.3f Hz, %ld periods in %ld samples, %d harmonics\n",
           r->f0, r->periods, r->win, r->n);
    printf("  %4s %10s %12s %12s %10s\n",
           "n", "Hz", "EXPECTED", "MEASURED", "GAIN dB");
    printf("  %4s %10s %12s %12s %10s\n",
           "----", "----------", "------------", "------------", "----------");
    for (int i = 0; i < r->n; i++)
        printf("  %4d %10.1f %12.6f %12.6f %+10.2f\n",
               i + 1, r->hz[i], r->expect[i], r->meas[i], r->db[i]);
}

/* Worst deviation from flat, which is the only number a self-check needs. */
static double worst_db(const struct saw_result *r, int *at)
{
    double w = 0.0;
    for (int i = 0; i < r->n; i++)
        if (fabs(r->db[i]) > w) { w = fabs(r->db[i]); if (at) *at = i; }
    return w;
}

/* --- blocks under test ----------------------------------------------------- */

/* 1. Nothing at all. The harness measuring itself. */
static double thru_tick(double x, void *) { return x; }

/* 2. Nothing at all, but through the engine's sample format. Separates "the
 *    harness is wrong" from "16-bit has a noise floor", so the filter
 *    numbers below can be read against the right zero. */
#define Q15_SCALE 16000.0
static double q15_tick(double x, void *)
{
    long v = lround(x * Q15_SCALE);
    if (v >  32767) v =  32767;
    if (v < -32768) v = -32768;
    return (double)v / Q15_SCALE;
}

/* 3. A known constant gain. Proves the dB arithmetic, not the DSP. */
static double half_tick(double x, void *) { return 0.5 * x; }

/* 4. The voice lowpass. This is the adapter pattern every other probe will
 *    copy: scale in, tick, scale out, and keep an eye on saturation so a
 *    clipped measurement cannot be mistaken for a filter curve. */
struct lp_ctx {
    fm1_filter_t f;
    int32_t      peak;      /* largest |sample| seen at the q15 boundary */
};

static double lp_tick(double x, void *vp)
{
    struct lp_ctx *c = (struct lp_ctx *)vp;
    long v = lround(x * Q15_SCALE);
    if (v >  32767) v =  32767;
    if (v < -32768) v = -32768;
    int32_t y = fm1_filter_tick(&c->f, (q15_t)v);
    int32_t a = y < 0 ? -y : y;
    if (a > c->peak) c->peak = a;
    return (double)y / Q15_SCALE;
}

static void lp_setup(struct lp_ctx *c, uint8_t cut, uint8_t res, uint8_t poles)
{
    fm1_filter_init(&c->f);
    fm1_filter_set_mode(&c->f, F_LP);
    fm1_filter_set_poles(&c->f, poles);
    fm1_filter_set_cut(&c->f, cut);
    fm1_filter_set_res(&c->f, res);
    c->peak = 0;
}

static double note_hz(int n) { return 440.0 * pow(2.0, (n - 69) / 12.0); }

static void lowpass(double f0, const char *slope, uint8_t poles,
                    uint8_t cut, uint8_t res)
{
    static struct saw_result r;
    struct lp_ctx c;
    char hdr[160];

    lp_setup(&c, cut, res, poles);
    if (!saw_response_full(f0, lp_tick, &c, &r)) { printf("  (failed)\n"); return; }

    snprintf(hdr, sizeof hdr,
             "VOICE LOWPASS %s, CUT %u (knob says %.0f Hz), RES %u",
             slope, cut, note_hz(cut + FM1_TPT_CUT_OFFSET), res);
    table(hdr, &r);
    printf("  peak at the q15 boundary: %d of 32767%s\n",
           c.peak, c.peak >= 32767 ? "   *** SATURATED, result invalid ***" : "");

    /* Where the curve crosses -3 dB, read off the harmonics we already have.
     * No extra sweep: the single pass above already contains the answer. */
    for (int i = 1; i < r.n; i++) {
        if (r.db[i] <= -3.0 && r.db[i - 1] > -3.0) {
            double t = (r.db[i - 1] + 3.0) / (r.db[i - 1] - r.db[i]);
            double hz = r.hz[i - 1] + t * (r.hz[i] - r.hz[i - 1]);
            printf("  -3 dB at %.0f Hz (knob says %.0f, ratio %.2fx)\n",
                   hz, note_hz(cut + FM1_TPT_CUT_OFFSET),
                   hz / note_hz(cut + FM1_TPT_CUT_OFFSET));
            break;
        }
    }
}

/* --- the self-check -------------------------------------------------------- */

#define TOL_DB 0.001           /* pass-through must be flat to a thousandth */

static int selfcheck(void)
{
    static struct saw_result r;
    double db[SAW_MAX_H] = { 0.0 };
    int nh = 0, at = 0, bad = 0;
    double w;

    printf("=== SELF-CHECK ========================================"
           "=========================\n");
    printf("A measurement tool that has not measured a known-flat path is "
           "worthless.\n");

    /* The one that matters: no block at all, every harmonic must read 0 dB. */
    saw_response_full(440.0, thru_tick, 0, &r);
    table("PASS-THROUGH (no block). Every GAIN dB must be 0.00.", &r);
    w = worst_db(&r, &at);
    printf("  worst deviation %+.6f dB at %.1f Hz (n=%d)  ->  %s "
           "(tolerance %.3f dB)\n",
           r.db[at], r.hz[at], at + 1, w <= TOL_DB ? "PASS" : "FAIL", TOL_DB);
    if (w > TOL_DB) bad++;

    /* Same thing with far more harmonics, to show the result is not an
     * artefact of this particular f0. */
    saw_response_full(55.0, thru_tick, 0, &r);
    w = worst_db(&r, &at);
    printf("\n  pass-through, f0 %.3f Hz, %d harmonics up to %.0f Hz:"
           "  worst %+.6f dB  ->  %s\n",
           r.f0, r.n, r.hz[r.n - 1], r.db[at], w <= TOL_DB ? "PASS" : "FAIL");
    if (w > TOL_DB) bad++;

    /* The dB arithmetic itself: a block of gain 0.5 must read -6.0206 dB
     * everywhere, not 0 and not -3. */
    saw_response(440.0, half_tick, 0, db, &nh);
    {
        double lo = db[0], hi = db[0];
        for (int i = 0; i < nh; i++) { if (db[i] < lo) lo = db[i];
                                       if (db[i] > hi) hi = db[i]; }
        int ok = fabs(lo - -6.0206) < 0.01 && fabs(hi - -6.0206) < 0.01;
        printf("  constant 0.5x block, %d harmonics: %+.4f .. %+.4f dB "
               "(expect -6.0206)  ->  %s\n", nh, lo, hi, ok ? "PASS" : "FAIL");
        if (!ok) bad++;
    }

    /* And the floor the engine measurements actually sit on: the same
     * pass-through, but round-tripped through 16-bit. Not a harness error --
     * a property of the format, and worth knowing before reading a -0.02 dB
     * as a filter doing something. */
    saw_response_full(440.0, q15_tick, 0, &r);
    w = worst_db(&r, &at);
    printf("  q15 round-trip (quantisation only): worst %+.6f dB at %.1f Hz"
           "  -- this is the engine's floor, not an error\n", r.db[at], r.hz[at]);

    printf("\nSELF-CHECK: %s\n", bad ? "FAILED" : "PASSED");
    printf("======================================================"
           "=========================\n");
    return bad;
}

int main(void)
{
    if (selfcheck()) {
        printf("\nHarness self-check failed; measurements below would be "
               "meaningless. Stopping.\n");
        return 1;
    }

    printf("\n\n=== VOICE LOWPASS ====================================="
           "=========================\n");
    printf("One additive saw in, every harmonic read out. GAIN dB is the "
           "filter's response\nat that frequency, against a source whose "
           "level there is known exactly.\n");

    lowpass(440.0, "12 dB (FP_12)", FP_12, 84, 0);
    lowpass(440.0, "12 dB (FP_12)", FP_12, 96, 0);
    lowpass(440.0, "24 dB (FP_24)", FP_24, 84, 0);
    lowpass(440.0, "12 dB (FP_12)", FP_12, 84, 100);

    return 0;
}
