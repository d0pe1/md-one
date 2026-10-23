/* SPDX-License-Identifier: MIT
 *
 * Handing half a block to a second worker.
 *
 * THIS IS AN INTERFACE AND NOT AN IMPLEMENTATION, for a licence reason that
 * is worth stating plainly: the second core's HAL lives in `firmware/` and
 * is GPL-3.0 (it is Felucca's, carrying X0X's and Melodee's work). `dsp/` is
 * MIT and must stay GPL-free -- so the engine may not include that header,
 * not even to call it. It calls through here instead, and the firmware binds
 * its HAL in at boot. Declaring a function pointer is not deriving from what
 * ends up behind it.
 *
 * The same seam is what makes the split TESTABLE. On a host there is no
 * second core, so `dsp/tests/par_double.cc` binds a double that can run a
 * job inline, on a real thread, on a slow erratic thread, or lose it
 * entirely -- and the render has to produce identical output in every one
 * of those. That is the whole verification strategy, because the emulator
 * cannot answer it: it interleaves two cores but its own notes say the real
 * cpu1 entry chain is unknown and interrupts are not modelled.
 *
 * THE CONTRACT, and every part of it matters:
 *
 *   run(fn, arg)  hands fn(arg) over. 1 = taken, 0 = not -- and 0 is not an
 *                 error, it is the normal single-core answer. A caller that
 *                 ignores it silently drops the work.
 *
 *   wait()        0 = the job finished. -1 = it did NOT, the worker is held
 *                 from now on, AND THE CALLER MUST RUN THE JOB ITSELF. This
 *                 is the only acceptable failure for an audio path: one
 *                 glitch and then one core, never silence.
 *
 *   A JOB MUST THEREFORE BE SAFE TO RUN TWICE. The worker may have been
 *   stopped part-way through, so a job writes its outputs rather than
 *   accumulating into them, and clears what it is about to fill. Anything
 *   that reads-modifies-writes shared state cannot be a job.
 *
 *   Exactly one job may be outstanding, and nothing may touch what it works
 *   on between run() and wait().
 */
#ifndef FM1_PAR_H
#define FM1_PAR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* A worker exists and is answering. False means every caller does its
     * own work, which must stay a supported path forever -- some units
     * cannot run their second core at all (see firmware/hal/fm1_cpu1.h). */
    int (*on)(void);
    int (*run)(void (*fn)(uint32_t), uint32_t arg);
    int (*wait)(void);
} fm1_par_ops_t;

/* Bound once, before any render, and read-only afterwards -- both cores see
 * it and nothing may rebind it while a job is outstanding.
 *
 * Unbound it is the single-core answer: nothing is handed anywhere and every
 * caller does its own work, which is exactly what the engine did before any
 * of this existed. An unbound build therefore behaves as it always has. */
extern const fm1_par_ops_t *fm1_par;
extern const fm1_par_ops_t fm1_par_single;

void fm1_par_bind(const fm1_par_ops_t *ops);

#ifdef __cplusplus
}
#endif

#endif /* FM1_PAR_H */
