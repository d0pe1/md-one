/* SPDX-License-Identifier: MIT
 *
 * THE WHOLE LIBM PLAITS NEEDS, AND IT IS TWO FUNCTIONS.
 *
 * Ours, not Mutable's, and it lives beside the vendored tree for the same
 * reason fm1_braids.cc does: it exists to serve that tree and nothing else
 * includes it.
 *
 * The surface was MEASURED rather than guessed. Every .cc under
 * references/eurorack/plaits and .../stmlib was compiled for pi32v2 with
 * hardware float, and the union of their undefined libm symbols is:
 *
 *     fabsf   sqrtf
 *
 * That is all of it. docs/BRAIDS_PORT.md predicted "stmlib needs only sqrtf,
 * sinf, cosf and fabsf, none at audio rate" and was nearly right: the two
 * trigonometric ones do not survive -Os, because stmlib reaches its tables
 * instead -- and fabsf is NOT off the audio path. String::ProcessInternal
 * calls it inside the sample loop, which is why it is a sign-bit clear here
 * and not a branch.
 *
 * WHY THIS IS NOT fm1-base's fastmath.h. That one is a full single-precision
 * libm -- expf log2f powf tanhf sinf cosf tanf sqrtf -- because fm1-base
 * needs them. We measured what WE need and it is two. If a later engine
 * reaches for exp2f, add exp2f AND a test for it; do not import eight
 * functions on the strength of a filename.
 *
 * NOT FOR dsp/. dsp/ is integer-only and stays that way -- its reasons are
 * portability and bit-exact host/device agreement, not the silicon. This
 * sits under dsp/mi/ with the float code it serves.
 */
#ifndef FM1_FASTMATH_H
#define FM1_FASTMATH_H

#ifdef __cplusplus
extern "C" {
#endif

/* |x|, by clearing the sign bit. Exact for every input including zero,
 * infinity and NaN, and branchless -- it is on the audio path. */
float fm1_fabsf(float x);

/* sqrt(x), Newton-Raphson from the exponent-halving guess.
 *
 * The chip has hardware DIVIDE (one instruction), which is what makes the
 * classic iteration cheap here; the usual reason to prefer the
 * reciprocal-sqrt form is that divide is expensive, and on this part it is
 * not. dsp/tests/test_fastmath.c measures the actual error bound against the
 * host's libm rather than this comment asserting one.
 *
 * x <= 0 returns 0 rather than NaN: Plaits only ever takes the root of a
 * magnitude, a NaN would propagate silently through a filter state, and zero
 * is the value that leaves the next sample audible rather than dead. */
float fm1_sqrtf(float x);

#ifdef __cplusplus
}
#endif

#endif /* FM1_FASTMATH_H */
