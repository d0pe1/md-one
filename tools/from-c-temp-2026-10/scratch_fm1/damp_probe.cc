/* scratch: what corner does the delay's damping one-pole actually sit at? */
#include <stdio.h>
#include <math.h>
#include "fm1_tpt.h"


static double corner_of(int32_t pitch)
{
    fm1_tpt1_t t; fm1_tpt1_init(&t);
    fm1_tpt1_set_pitch(&t, pitch);
    double g1 = (double)t.g1 / 16777216.0;      /* Q24 */
    double g  = g1 / (1.0 - g1);                /* g = tan(pi fc / fs) */
    return atan(g) * 44100.0 / M_PI;
}

/* measured: step a unit-amplitude sine through the integer filter */
static double meas_gain_db(int32_t pitch, double f)
{
    fm1_tpt1_t t; fm1_tpt1_init(&t);
    fm1_tpt1_set_pitch(&t, pitch);
    const int N = 44100 * 2;
    double A = 8000.0, re = 0, im = 0;
    for (int i = 0; i < N; i++) {
        double ph = 2.0 * M_PI * f * i / 44100.0;
        int32_t y = fm1_tpt1_lp(&t, (int32_t)lround(A * sin(ph)));
        if (i >= N / 2) { re += y * cos(ph); im += y * sin(ph); }
    }
    long M = N / 2;
    double mag = 2.0 * sqrt(re * re + im * im) / (double)M;
    return 20.0 * log10(mag / A);
}

int main(void)
{
    printf("pitch arg -> analytic corner (Hz)\n");
    int notes[] = { 64, 90, 100, 108, 116, 120, 127 };
    for (unsigned i = 0; i < sizeof notes / sizeof notes[0]; i++)
        printf("  set_pitch(%3d*128) -> %9.1f Hz\n", notes[i], corner_of(notes[i] * 128));

    printf("\nmeasured gain of the one-pole at set_pitch(108*128):\n");
    double fc = corner_of(108 * 128);
    double fs[] = { 100, 500, 1000, 2000, 4186, fc, 8000, 16000 };
    for (unsigned i = 0; i < sizeof fs / sizeof fs[0]; i++)
        printf("  %9.1f Hz  %+7.3f dB\n", fs[i], meas_gain_db(108 * 128, fs[i]));
    return 0;
}
