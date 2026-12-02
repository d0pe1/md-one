/* SPDX-License-Identifier: MIT
 *
 * dsp/mi/fm1_fastmath.c against the host's own libm.
 *
 * THE POINT IS THE BOUND, NOT THE PASS. fm1_sqrtf's header says three Newton
 * iterations converge past what a float holds; this measures what they
 * actually do and fails if it is worse than one ULP-ish. A comment asserting
 * an error bound is a comment; this is the bound.
 *
 * It tests the ALGORITHM on the host, which is the half that can be wrong in
 * an interesting way. The device's codegen is exercised by the Plaits probe
 * linking and running against it.
 */
#include "../mi/fm1_fastmath.h"

#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

static int failures;

static void ok(int cond, const char *what, const char *detail)
{
    printf("  %-56s %s\n", what, cond ? "ok" : "FAIL");
    if (!cond) {
        if (detail && *detail) printf("      %s\n", detail);
        failures++;
    }
}

static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, sizeof u); return u; }

int main(void)
{
    char d[160];

    printf("\nfm1_fabsf: exact, including the awkward inputs\n");
    {
        int exact = 1;
        /* Every float is a magnitude with a sign bit, so "exact" is literal:
         * the result must be bit-for-bit the host's. */
        for (double e = 1e-30; e < 1e30; e *= 3.7) {
            float x = (float)e;
            exact &= bits(fm1_fabsf(x))  == bits(fabsf(x));
            exact &= bits(fm1_fabsf(-x)) == bits(fabsf(-x));
        }
        ok(exact, "matches libm bit-for-bit over 1e-30 .. 1e30", "");
    }
    ok(bits(fm1_fabsf(0.0f))  == bits(0.0f), "fabsf(+0) is +0", "");
    ok(bits(fm1_fabsf(-0.0f)) == bits(0.0f), "fabsf(-0) is +0, not -0", "");
    ok(fm1_fabsf(-INFINITY) == INFINITY,     "fabsf(-inf) is +inf", "");
    ok(isnan(fm1_fabsf(NAN)),                "fabsf(NaN) is NaN", "");

    printf("\nfm1_sqrtf: how far from the host's, over the range audio uses\n");
    {
        double worst = 0.0;
        float worst_at = 0.0f;
        /* 1e-12 .. 1e12 covers everything a filter state or an amplitude can
         * reach before it is nonsense anyway. Stepped by a non-round ratio so
         * the sample points are not all near powers of two, which is exactly
         * where this algorithm is at its best. */
        for (double v = 1e-12; v < 1e12; v *= 1.0009) {
            float x = (float)v;
            double got = fm1_sqrtf(x), want = sqrt((double)x);
            double rel = fabs(got - want) / want;
            if (rel > worst) { worst = rel; worst_at = x; }
        }
        snprintf(d, sizeof d, "worst relative error %.3e at x = %g", worst, worst_at);
        /* 1.2e-7 is a shade over one float ULP (2^-23 = 1.19e-7). Anything
         * inside that is as good as the type allows. */
        ok(worst < 1.2e-7, "within one ULP across 1e-12 .. 1e12", d);
        printf("      %s\n", d);
    }
    {
        int exact = 1;
        char bad[64] = "";
        /* Perfect squares are where an approximation is most visibly wrong,
         * and where a musician would notice: these are the ratios. */
        for (int i = 1; i <= 4096; i++) {
            float x = (float)(i * i);
            if (fm1_sqrtf(x) != (float)i) {
                exact = 0;
                if (!*bad) snprintf(bad, sizeof bad, "first miss at %d*%d", i, i);
            }
        }
        ok(exact, "exact on the first 4096 perfect squares", bad);
    }
    ok(fm1_sqrtf(0.0f) == 0.0f,     "sqrtf(0) is 0", "");
    ok(fm1_sqrtf(-1.0f) == 0.0f,    "sqrtf(negative) is 0, not NaN", "");
    ok(fm1_sqrtf(-0.0f) == 0.0f,    "sqrtf(-0) is 0", "");
    ok(fm1_sqrtf(NAN) == 0.0f,      "sqrtf(NaN) is 0, not NaN", "");
    ok(fm1_sqrtf(INFINITY) == INFINITY, "sqrtf(inf) is inf", "");

    printf("\n%s\n", failures ? "  FAILURES" : "  all checks passed.");
    return failures ? 1 : 0;
}
