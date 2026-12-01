/* SPDX-License-Identifier: MIT
 *
 * SCRATCH, AND DECLARATIONS ONLY. Enough <math.h> for Plaits and stmlib to
 * COMPILE, so their instruction counts can be compared soft-float against
 * hardware float. Nothing here is defined, because nothing is linked: the
 * measurement is `clang -c`, and an undefined sqrtf costs exactly nothing
 * until someone tries to make an image out of it.
 *
 * dsp/mi/shim has no math.h because Braids needs no transcendentals -- it is
 * 0.0 float tokens per 100 lines, which is why it was the one that ported.
 *
 * A real port needs the other half. fm1-base ships include/fastmath.h: a
 * single-precision libm (expf log2f powf tanhf sinf cosf tanf sqrtf) with
 * every bound checked against libm. That is a deliverable, not a shim.
 */
#ifndef FM1_FPSHIM_MATH_H
#define FM1_FPSHIM_MATH_H

#ifdef __cplusplus
extern "C" {
#endif

float sqrtf(float);
float fabsf(float);
float floorf(float);
float ceilf(float);
float roundf(float);
float truncf(float);
float fmodf(float, float);
float powf(float, float);
float expf(float);
float exp2f(float);
float logf(float);
float log2f(float);
float log10f(float);
float sinf(float);
float cosf(float);
float tanf(float);
float asinf(float);
float acosf(float);
float atanf(float);
float atan2f(float, float);
float sinhf(float);
float coshf(float);
float tanhf(float);
float copysignf(float, float);
float fminf(float, float);
float fmaxf(float, float);

double sqrt(double);
double fabs(double);
double floor(double);
double ceil(double);
double pow(double, double);
double exp(double);
double log(double);
double log2(double);
double sin(double);
double cos(double);
double tan(double);
double atan(double);
double atan2(double, double);

#ifdef __cplusplus
}
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_PI_2
#define M_PI_2 1.57079632679489661923
#endif
#ifndef M_E
#define M_E 2.71828182845904523536
#endif

#endif /* FM1_FPSHIM_MATH_H */
