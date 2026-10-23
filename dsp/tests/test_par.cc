/* SPDX-License-Identifier: MIT
 *
 * Tests for the second-worker seam (dsp/shared/fm1_par.h) and the host
 * double that stands in for the FM-1's core 1 (par_double.cc).
 *
 * These test the HARNESS, not the engine, and they come first for a reason:
 * the whole plan for verifying the render split is "run it every way the
 * worker can behave and require identical output". If the harness itself
 * gets the orderings wrong, that plan produces confident nonsense.
 *
 * What has to hold:
 *   - every job handed over runs EXACTLY ONCE, whoever runs it;
 *   - a refused hand-over is not an error and loses no work;
 *   - a LOST job comes back to the caller, and the worker stays held after
 *     -- one glitch, then one core, which is what the hardware does;
 *   - the end state is IDENTICAL in every mode. This is the property the
 *     split rests on, and it is tested here on a trivial workload so that
 *     a failure in step 4 means the engine is wrong rather than this.
 */
#include "../shared/fm1_par.h"
#include "par_double.cc"

#include <stdio.h>
#include <string.h>

using namespace fm1par;

static int failures;

static void ok(int cond, const char *what, const char *detail)
{
    printf("  [%s] %s%s%s\n", cond ? "ok" : "FAIL", what,
           !cond && detail ? " -- " : "", !cond && detail ? detail : "");
    if (!cond) failures++;
}

/* The workload. WRITES its slice rather than accumulating into it, which is
 * the contract a job has to meet: the worker may be stopped part-way and the
 * caller re-runs it, so running twice must land in the same place. */
#define NSLICE 16
#define SLICEN 32
static int32_t out[NSLICE][SLICEN];
static int     ran_count[NSLICE];

static void job(uint32_t slice)
{
    uint32_t s = slice * 2654435761u + 1u;
    int i;
    if (slice >= NSLICE) return;
    for (i = 0; i < SLICEN; i++) {
        s = s * 1664525u + 1013904223u;
        out[slice][i] = (int32_t)(s >> 8);
    }
    ran_count[slice]++;
}

/* One "block": hand slice n over, do slice n+1 here, then join -- and run
 * the handed slice ourselves if the worker lost it. Exactly the shape the
 * engine will use. */
static void block(uint32_t a, uint32_t b)
{
    int handed = fm1_par->run(job, a);
    job(b);
    if (handed) {
        if (fm1_par->wait() != 0) job(a);   /* lost: take it back */
    } else {
        job(a);                              /* refused: ours all along */
    }
}

static void run_all(void)
{
    uint32_t i;
    memset(out, 0, sizeof out);
    memset(ran_count, 0, sizeof ran_count);
    for (i = 0; i < NSLICE; i += 2)
        block(i, i + 1);
}

int main(void)
{
    static int32_t ref[NSLICE][SLICEN];
    const Mode modes[] = { PAR_REFUSE, PAR_INLINE, PAR_THREAD, PAR_CHAOS };
    int m;

    /* UNBUFFERED. A deadlock in this harness has to show where it hung, and
     * a buffered stdout loses every line of that -- the first run of this
     * file hung with no output at all, which said nothing about which mode
     * was at fault. (It was PAR_LOSE: it took the threaded path with no
     * thread running and waited on a condition variable nobody signals.) */
    setvbuf(stdout, 0, _IONBF, 0);
    printf("the second-worker seam\n");

    /* The reference: no worker bound at all, so the engine path is exactly
     * what it was before any of this existed. */
    fm1_par_bind(0);
    ok(fm1_par->on() == 0, "an unbound build reports no worker",
       "the default is not single-core, so an untouched build would change");
    run_all();
    memcpy(ref, out, sizeof ref);
    {
        int once = 1;
        for (int i = 0; i < NSLICE; i++) if (ran_count[i] != 1) once = 0;
        ok(once, "unbound: every slice ran exactly once", 0);
    }

    for (m = 0; m < (int)(sizeof modes / sizeof modes[0]); m++) {
        int once = 1, same;
        begin(modes[m], -1, 0x1234u + (uint32_t)m);
        run_all();
        for (int i = 0; i < NSLICE; i++) if (ran_count[i] != 1) once = 0;
        same = memcmp(ref, out, sizeof ref) == 0;
        printf("    %-7s jobs %2ld ran-by-worker %2ld\n",
               name(modes[m]), jobs(), ran());
        ok(once, "every slice ran exactly once", "a job was run twice or dropped");
        ok(same, "output identical to the single-core reference",
           "the mode changes the result, so the split is not transparent");
        end();
    }

    /* A LOST JOB. The worker takes it, never finishes, wait() says so, and
     * the caller runs it. After that the worker stays held: the hardware
     * does not come back, and pretending otherwise would hide a dying unit
     * behind an intermittent glitch. */
    {
        int once = 1, same;
        begin(PAR_LOSE, 2);           /* drop the third hand-over */
        run_all();
        for (int i = 0; i < NSLICE; i++) if (ran_count[i] != 1) once = 0;
        same = memcmp(ref, out, sizeof ref) == 0;
        printf("    %-7s jobs %2ld ran-by-worker %2ld lost %ld held %d\n",
               name(PAR_LOSE), jobs(), ran(), lost(), held());
        ok(lost() == 1, "exactly one job came back to the caller", 0);
        ok(held() == 1, "the worker is held after losing one",
           "it would be handed more work after proving it cannot finish any");
        ok(once, "the lost slice still ran exactly once",
           "a job run twice must land in the same place -- it did not");
        ok(same, "a lost job changes nothing about the output",
           "the fallback path does not reproduce the work");
        /* and nothing is handed over afterwards */
        ok(fm1_par->on() == 0, "a held worker reports itself unavailable", 0);
        end();
    }

    printf("\n%d failure%s\n", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
