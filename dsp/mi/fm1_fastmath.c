/* SPDX-License-Identifier: MIT -- see fm1_fastmath.h for why this is two
 * functions and not eight. */
#include "fm1_fastmath.h"

#include <stdint.h>

/* THROUGH __builtin_memcpy, NOT A UNION, A CAST, OR <string.h>. Type-punning a float through a
 * uint32_t union is undefined behaviour in C99 strictly read, and a cast
 * through a pointer breaks strict aliasing outright -- which matters because
 * this is compiled at -Os on two different compilers and only one of them is
 * the one anybody runs the tests on. Every compiler in use folds these to a
 * register move.
 *
 * The BUILTIN rather than the header, because the probe image is
 * -ffreestanding and has no <string.h> -- and because this must not depend
 * on a libc that, on the target, does not exist. */
static inline uint32_t bits_of(float f)
{
    uint32_t u;
    __builtin_memcpy(&u, &f, sizeof u);
    return u;
}

static inline float float_of(uint32_t u)
{
    float f;
    __builtin_memcpy(&f, &u, sizeof f);
    return f;
}

float fm1_fabsf(float x)
{
    return float_of(bits_of(x) & 0x7FFFFFFFu);
}

float fm1_sqrtf(float x)
{
    float y;

    /* Covers +-0, every negative, and NaN (which compares false against
     * everything, so the `!(x > 0)` form catches it where `x <= 0` would
     * not). Infinity falls through and the iteration leaves it infinite. */
    if (!(x > 0.0f))
        return 0.0f;

    /* +INFINITY, EXPLICITLY, because the iteration cannot survive it: the
     * first pass gives 0.5*(y + inf/y) = inf and the second then evaluates
     * inf/inf, which is NaN. The test caught this; the three lines of
     * reasoning above it did not. */
    if (bits_of(x) == 0x7F800000u)
        return x;

    /* The exponent-halving guess: shifting the raw bits right by one halves
     * the exponent and mangles the mantissa, and the constant repairs the
     * bias and centres the error. Good to about 3%. */
    y = float_of(0x1FBD1DF5u + (bits_of(x) >> 1));

    /* Newton on y = (y + x/y)/2, which doubles the correct digits each pass:
     * 3% -> 5e-4 -> 1e-7 -> below what a float holds. Three, because two
     * leaves 1e-7 relative, and the fourth cannot improve a 24-bit mantissa.
     * dsp/tests/test_fastmath.c is what actually bounds this. */
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    y = 0.5f * (y + x / y);
    return y;
}

/* THE LIBM SPELLINGS, FOR THE FREESTANDING BUILD ONLY.
 *
 * Plaits and stmlib call fabsf and sqrtf, not fm1_fabsf and fm1_sqrtf, and a
 * probe image links no libc to supply them. Defining them unconditionally
 * would collide with the host's own libm the moment dsp/tests/test_fastmath.c
 * -- which compares against exactly that libm -- was built, so the comparison
 * would be against ourselves and would pass by construction.
 *
 * So the aliases are opt-in, and only the target build opts in. */
#ifdef FM1_FASTMATH_PROVIDE_LIBM
/* extern "C" EXPLICITLY. This file is compiled by clang++ along with the rest
 * of the probe, and the header's own extern "C" has closed by here -- so
 * without this the aliases are emitted as _Z5fabsff and _Z5sqrtff and do not
 * satisfy stmlib's C-linkage reference. The link error then names `fabsf` as
 * undefined while the object plainly contains a `fabsf`, which is the
 * confusing part. */
#ifdef __cplusplus
extern "C" {
#endif
float fabsf(float x) { return fm1_fabsf(x); }
float sqrtf(float x) { return fm1_sqrtf(x); }
#ifdef __cplusplus
}
#endif
#endif
