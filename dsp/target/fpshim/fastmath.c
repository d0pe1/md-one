/* SPDX-License-Identifier: MIT
 *
 * The SMALLEST libm that lets Plaits' resonators link, for measurement.
 *
 * docs/BRAIDS_PORT.md predicted exactly this surface: "stmlib needs only
 * sqrtf, sinf, cosf and fabsf, none at audio rate". It was half right --
 * String::ProcessInternal calls fabsf INSIDE the sample loop -- which is
 * why fabsf here is a sign-bit clear rather than a call to anything.
 *
 * NOT A DELIVERABLE. fm1-base ships include/fastmath.h, a real
 * single-precision libm with every bound checked against the host's. This
 * is two functions written to make a number appear.
 */
#include <stdint.h>
/* Compiled by clang++ with the rest of the probe, so WITHOUT this the
 * definitions get C++ linkage and do not satisfy the extern "C"
 * declarations stmlib calls through. */
#include "math.h"

float fabsf(float x)
{
    union { float f; uint32_t u; } v = { x };
    v.u &= 0x7FFFFFFFu;
    return v.f;
}

/* Newton-Raphson from the classic exponent-halving guess. Two iterations is
 * about 1e-6 relative, which is below the noise of anything measured here. */
float sqrtf(float x)
{
    union { float f; uint32_t u; } v = { x };
    if (x <= 0.0f) return 0.0f;
    v.u = 0x1FBD1DF5u + (v.u >> 1);          /* initial guess */
    v.f = 0.5f * (v.f + x / v.f);
    v.f = 0.5f * (v.f + x / v.f);
    return v.f;
}
