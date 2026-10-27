/* SPDX-License-Identifier: MIT
 *
 * What does the voice filter actually do, as against what the knob says?
 *
 * Reported from the device: with the 24 dB lowpass, raising CUT from about
 * 1.5 kHz towards the top of its range makes the whole signal QUIETER. A
 * lowpass opening up cannot do that -- its passband gain is 1 at every
 * cutoff -- so either the passband is collapsing or the filter is leaving
 * its stable region.
 *
 * Measures passband gain directly: a sine well below the corner, in, and the
 * steady-state amplitude out. Then sweeps the test tone to find where the
 * response has fallen 3 dB, which is the cutoff the filter is REALLY at.
 */
#include "../engine/fm1_drone.h"      /* pulls fm1_filter.h, and fm1_tpt.h under it */

#include <stdio.h>
#include <math.h>

using namespace fm1;

#define SR 44100.0

/* Steady-state gain at one frequency: settle, then peak-detect. */
static double gain_at(uint8_t cut, uint8_t res, uint8_t poles, uint8_t mode,
                      double hz)
{
    fm1_filter_t f;
    double ph = 0.0, step = 2.0 * M_PI * hz / SR;
    int32_t pk = 0;

    fm1_filter_init(&f);
    fm1_filter_set_mode(&f, mode);
    fm1_filter_set_poles(&f, poles);
    fm1_filter_set_cut(&f, cut);
    fm1_filter_set_res(&f, res);

    for (int i = 0; i < 20000; i++) {
        int32_t x = (int32_t)(16000.0 * sin(ph));
        ph += step;
        int32_t y = fm1_filter_tick(&f, (q15_t)x);
        if (i > 12000) {                       /* settled */
            int32_t a = y < 0 ? -y : y;
            if (a > pk) pk = a;
        }
    }
    return (double)pk / 16000.0;
}

/* MIDI note -> Hz, the unit the CUT knob is documented in. */
static double note_hz(int n) { return 440.0 * pow(2.0, (n - 69) / 12.0); }

/* THE ACTUAL FREQUENCY RESPONSE, which nothing here was measuring.
 *
 * top_end() below asks what a 110 Hz SAW's total RMS does as the cutoff
 * moves, and the answer is "almost nothing" -- a saw at 110 Hz keeps nearly
 * all its energy in the fundamental and the first few harmonics, so the
 * figure sits at +0.1 dB whatever the filter is doing above 2 kHz. It
 * passed while the filter ate the top of the band, because it was never
 * looking up there.
 *
 * This asks directly: one tone at a time, gain in dB, across the band, at
 * cutoffs the knob actually claims. Referenced to the filter's own 110 Hz
 * so what is printed is the SHAPE, not the overall level.
 */
static void response(const char *what, uint8_t poles, uint8_t res)
{
    static const double HZ[] = { 110, 440, 1000, 2000, 2900, 5200,
                                 8000, 10000, 12500, 16000 };
    static const uint8_t CUT[] = { 102, 112, 120, 127 };
    uint32_t i, j;

    printf("\n%s, RES %d -- gain in dB, one tone at a time\n", what, res);
    printf("  CUT  SAYS Hz ");
    for (j = 0; j < sizeof HZ / sizeof HZ[0]; j++) printf("%7.0f", HZ[j]);
    printf("\n");
    for (i = 0; i < sizeof CUT / sizeof CUT[0]; i++) {
        double ref = gain_at(CUT[i], res, poles, F_LP, 110.0);
        printf("  %3d %8.0f ", CUT[i], note_hz(CUT[i] + FM1_TPT_CUT_OFFSET));
        for (j = 0; j < sizeof HZ / sizeof HZ[0]; j++) {
            double g = gain_at(CUT[i], res, poles, F_LP, HZ[j]);
            printf("%7.1f", 20.0 * log10(g / (ref > 0 ? ref : 1e-9) + 1e-12));
        }
        printf("\n");
    }
}

/* Where the response is 3 dB down, found by scanning the test tone. */
static double corner(uint8_t cut, uint8_t res, uint8_t poles)
{
    double ref = gain_at(cut, res, poles, F_LP, 50.0);
    if (ref <= 0.0) return -1.0;
    for (double hz = 55.0; hz < 20000.0; hz *= 1.03) {
        if (gain_at(cut, res, poles, F_LP, hz) < ref * 0.7079)
            return hz;
    }
    return -1.0;
}

static void sweep(const char *what, uint8_t poles, uint8_t res)
{
    printf("\n%s, RES %u\n", what, res);
    printf("  %-6s %10s %12s %12s %12s\n",
           "CUT", "SAYS Hz", "PASSBAND", "REAL -3dB", "RATIO");
    printf("  %-6s %10s %12s %12s %12s\n",
           "------", "----------", "------------", "------------", "------------");
    for (int cut = 48; cut <= 127; cut += 8) {
        double says = note_hz(cut + FM1_TPT_CUT_OFFSET);
        double pb   = gain_at((uint8_t)cut, res, poles, F_LP, 50.0);
        double real = corner((uint8_t)cut, res, poles);
        printf("  %-6d %10.0f %9.2fx %12.0f %11.2fx\n",
               cut, says, pb, real, real > 0 ? real / says : 0.0);
    }
}

/* rms_saw() AND top_end() USED TO LIVE HERE, AND THEY ARE GONE ON PURPOSE.
 *
 * They pushed a naive 110 Hz saw through the filter and printed its TOTAL RMS
 * across the top of the cutoff knob, on the reasoning that a lowpass opening
 * up must never reduce total energy. The reasoning is right and the
 * measurement cannot test it: a 110 Hz saw keeps nearly all of its energy in
 * the first few harmonics, so that figure barely moves however the filter is
 * set. It read +0.1 dB while the filter was eating the top octave, which is
 * the fault the player eventually reported. Two paragraphs further up, the
 * comment on response() has been admitting this for as long as the function
 * survived it, and FILTER.md's audit still listed A1 and A2 as "measured only,
 * by top_end". Leaving a discredited number in the tool is how it gets cited
 * again.
 *
 * The claims those two were standing in for -- P1/A1, the passband is flat at
 * every knob position, and P3/A2, nothing gets quieter as the cutoff opens --
 * are now ASSERTED, per harmonic, in dsp/tests/test_mix.cc's
 * test_voice_filter_passband(), which the test gate runs. The rule that forced
 * the move is docs/dsp/README.md's: measure per harmonic, never total energy.
 *
 * response() below stays: it is already a per-frequency measurement.
 */

/* ---- the trapezoidal replacement ---------------------------------------- */

#include "../engine/fm1_tpt.h"

/* The divide helper has to be exact: a1 is the loop solution, and an error
 * there detunes every cutoff. Checked against real 64-bit arithmetic, which
 * the host has and the chip does not. */
static void check_recip(void)
{
    uint32_t worst_at = 0;
    int64_t worst = 0;

    for (uint32_t den = (1u << 24); den < (1u << 27); den += 9973u) {
        int64_t want = ((int64_t)1 << 48) / den;
        int64_t got  = fm1_tpt_recip(den);
        int64_t err  = want > got ? want - got : got - want;
        if (err > worst) { worst = err; worst_at = den; }
    }
    printf("\nfm1_tpt_recip vs exact 64-bit: worst error %lld at den %u\n",
           (long long)worst, worst_at);
}

static double tpt_gain_at(uint8_t cut, uint8_t res, int cascade, double hz)
{
    fm1_tpt_t a, b;
    double ph = 0.0, step = 2.0 * M_PI * hz / SR;
    int32_t pk = 0;

    fm1_tpt_init(&a); fm1_tpt_init(&b);
    fm1_tpt_set_res(&a, res);   fm1_tpt_set_res(&b, res);
    fm1_tpt_set_pitch(&a, cut * 128); fm1_tpt_set_pitch(&b, cut * 128);

    for (int i = 0; i < 20000; i++) {
        int32_t x = (int32_t)(16000.0 * sin(ph));
        ph += step;
        int32_t y = fm1_tpt_tick(&a, x).lp;
        if (cascade) y = fm1_tpt_tick(&b, y).lp;
        if (i > 12000) { int32_t m = y < 0 ? -y : y; if (m > pk) pk = m; }
    }
    return (double)pk / 16000.0;
}

static double tpt_corner(uint8_t cut, uint8_t res, int cascade)
{
    double ref = tpt_gain_at(cut, res, cascade, 50.0);
    if (ref <= 0.0) return -1.0;
    for (double hz = 55.0; hz < 21000.0; hz *= 1.02)
        if (tpt_gain_at(cut, res, cascade, hz) < ref * 0.7079) return hz;
    return -1.0;
}

static void tpt_sweep(const char *what, int cascade)
{
    printf("\nTPT %s, RES 0\n", what);
    printf("  %-6s %10s %12s %12s %10s\n",
           "CUT", "SAYS Hz", "PASSBAND", "REAL -3dB", "RATIO");
    printf("  %-6s %10s %12s %12s %10s\n",
           "------", "----------", "------------", "------------", "----------");
    for (int cut = 48; cut <= 127; cut += 8) {
        double says = note_hz(cut + FM1_TPT_CUT_OFFSET);
        double pb   = tpt_gain_at((uint8_t)cut, 0, cascade, 50.0);
        double real = tpt_corner((uint8_t)cut, 0, cascade);
        printf("  %-6d %10.0f %9.2fx %12.0f %9.2fx\n",
               cut, says, pb, real, real > 0 ? real / says : 0.0);
    }
}

int main(void)
{
    printf("Voice filter, LOWPASS. Passband measured at 50 Hz, gain 1.00 = unity.\n");
    printf("SAYS is what the knob claims (CUT read as a MIDI note).\n");
    check_recip();
    tpt_sweep("12 dB (one stage)", 0);
    tpt_sweep("24 dB (cascaded)",  1);
    sweep("12 dB (FP_12)", FP_12, 0);
    sweep("24 dB (FP_24)", FP_24, 0);
    sweep("6 dB  (FP_6)",  FP_6,  0);
    response("24 dB (FP_24)", FP_24, 0);
    response("12 dB (FP_12)", FP_12, 0);
    response("6 dB  (FP_6)",  FP_6,  0);
    printf("\nThe top of the knob is checked per harmonic now, and asserted "
           "rather than printed:\nsee test_voice_filter_passband() in "
           "dsp/tests/test_mix.cc (FILTER.md A1, A2, A11).\n");
    return 0;
}
