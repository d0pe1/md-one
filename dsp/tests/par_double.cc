/* SPDX-License-Identifier: MIT
 *
 * A stand-in for the FM-1's second core, for the host.
 *
 * The device cannot answer "is the split correct" -- it can only answer "does
 * it sound broken", after the fact, on one unit. The emulator cannot answer it
 * either: it interleaves two cores, but its own notes say the real cpu1 entry
 * chain is unknown and interrupts are not modelled. So correctness is proved
 * HERE, by running the same render through every way the real core 1 is
 * allowed to behave and requiring identical output from all of them.
 *
 * The modes, chosen from what the hardware actually does
 * (firmware/hal/fm1_cpu1.h):
 *
 *   PAR_INLINE   run() takes the job and wait() executes it, on the caller's
 *                thread. Not a cheat -- it is an ordering a real core 1 is
 *                allowed to produce (finishing only once core 0 waits).
 *   PAR_THREAD   a real worker thread. Finds anything that depends on the
 *                two halves not overlapping.
 *   PAR_CHAOS    a worker that pauses for an erratic while before and during
 *                the job, so the overlap window moves every block. The one
 *                that catches a race a fast thread happens to miss.
 *   PAR_LOSE     the Nth job is never completed: wait() returns -1 and the
 *                CALLER must run it. Exercises Jangada's finding -- some
 *                units' core 1 stops answering -- and proves a job is safe
 *                to run twice.
 *   PAR_REFUSE   run() always declines: the plain single-core path, which
 *                must stay supported forever.
 *
 * Under ThreadSanitizer, PAR_THREAD and PAR_CHAOS also answer "is there a
 * data race", which is a different question from "is the output the same".
 * Neither subsumes the other.
 */
#include "../shared/fm1_par.h"
#include "../shared/fm1_core.h"

#include <pthread.h>
#include <stdint.h>
#include <time.h>

namespace fm1par {

enum Mode { PAR_REFUSE = 0, PAR_INLINE, PAR_THREAD, PAR_CHAOS, PAR_LOSE };

namespace {

Mode            g_mode = PAR_REFUSE;
int             g_lose_at = -1;     /* job number to drop, PAR_LOSE */
long            g_jobs;             /* jobs handed over */
long            g_ran;              /* jobs the worker actually executed */
long            g_lost;             /* jobs the caller had to take back */
int             g_held;             /* the worker gave up, as the real one does */
uint32_t        g_chaos = 1u;

void (*volatile g_fn)(uint32_t);
volatile uint32_t g_arg;
volatile int    g_pending;
volatile int    g_done;

pthread_t       g_thread;
pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t  g_cv = PTHREAD_COND_INITIALIZER;
int             g_thread_up;
volatile int    g_quit;

/* Deterministic jitter. NOT rand(): a test that fails only on some runs and
 * cannot be re-run identically is worse than no test at all. */
uint32_t chaos_next(void)
{
    g_chaos = g_chaos * 1664525u + 1013904223u;
    return g_chaos >> 16;
}

void chaos_pause(void)
{
    struct timespec t;
    if (g_mode != PAR_CHAOS) return;
    t.tv_sec = 0;
    t.tv_nsec = (long)(chaos_next() % 200000u);       /* 0..0.2 ms */
    nanosleep(&t, 0);
}

void *worker(void *)
{
    /* THIS THREAD IS CORE 1. Without this the double shares the main
     * thread's per-core state -- the very thing fm1_core.h exists to keep
     * apart -- and the harness quietly stops modelling two cores at all.
     * test_split found it: two modes diverged from the single-core render,
     * at a different block each run. */
    fm1_host_core_id = 1u;

    for (;;) {
        void (*fn)(uint32_t);
        uint32_t arg;

        pthread_mutex_lock(&g_m);
        while (!g_pending && !g_quit)
            pthread_cond_wait(&g_cv, &g_m);
        if (g_quit) { pthread_mutex_unlock(&g_m); return 0; }
        fn = g_fn;
        arg = g_arg;
        pthread_mutex_unlock(&g_m);

        chaos_pause();
        if (fn) { fn(arg); g_ran++; }
        chaos_pause();

        pthread_mutex_lock(&g_m);
        g_done = 1;
        g_pending = 0;
        pthread_cond_broadcast(&g_cv);
        pthread_mutex_unlock(&g_m);
    }
}

int op_on(void)
{
    return !g_held && g_mode != PAR_REFUSE;
}

int op_run(void (*fn)(uint32_t), uint32_t arg)
{
    if (!op_on()) return 0;
    g_jobs++;

    /* The job this mode is told to lose: taken, then never finished. The
     * real core 1 does exactly this -- it stops answering mid-flight and
     * fm1_cpu1_wait() times out on it. */
    if (g_mode == PAR_LOSE && g_lose_at >= 0 && g_jobs == g_lose_at + 1) {
        g_fn = 0;
        g_arg = arg;
        g_done = 0;
        g_pending = 0;
        return 1;
    }

    if (g_mode == PAR_INLINE) {
        g_fn = fn;
        g_arg = arg;
        g_done = 0;
        g_pending = 1;
        return 1;
    }

    pthread_mutex_lock(&g_m);
    g_fn = fn;
    g_arg = arg;
    g_done = 0;
    g_pending = 1;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_m);
    return 1;
}

int op_wait(void)
{
    if (g_mode == PAR_LOSE && !g_fn && !g_done) {
        /* Held from now on, exactly as the hardware is after a timeout:
         * one glitch, then one core, for the rest of the run. */
        g_held = 1;
        g_lost++;
        return -1;
    }

    if (g_mode == PAR_INLINE) {
        if (g_pending && g_fn) { g_fn(g_arg); g_ran++; }
        g_pending = 0;
        g_done = 1;
        return 0;
    }

    pthread_mutex_lock(&g_m);
    while (!g_done)
        pthread_cond_wait(&g_cv, &g_m);
    pthread_mutex_unlock(&g_m);
    return 0;
}

const fm1_par_ops_t OPS = { op_on, op_run, op_wait };

}  // namespace

/* `lose_at` is the 0-based job number to drop, -1 for none. `seed` makes
 * PAR_CHAOS reproducible: same seed, same jitter, same run. */
void begin(Mode m, int lose_at = -1, uint32_t seed = 1u)
{
    g_mode = m;
    g_lose_at = lose_at;
    g_jobs = g_ran = g_lost = 0;
    g_held = 0;
    g_chaos = seed ? seed : 1u;
    g_fn = 0;
    g_pending = g_done = 0;

    /* PAR_LOSE needs the worker too: it drops ONE job and runs every other
     * one for real. Leaving it threadless deadlocked -- op_run took the
     * threaded path and signalled a condition variable nobody was waiting
     * on, so op_wait blocked forever on the first job it did NOT lose. */
    if (m != PAR_REFUSE && m != PAR_INLINE && !g_thread_up) {
        g_quit = 0;
        pthread_create(&g_thread, 0, worker, 0);
        g_thread_up = 1;
    }
    fm1_par_bind(&OPS);
}

void end(void)
{
    if (g_thread_up) {
        pthread_mutex_lock(&g_m);
        g_quit = 1;
        pthread_cond_broadcast(&g_cv);
        pthread_mutex_unlock(&g_m);
        pthread_join(g_thread, 0);
        g_thread_up = 0;
    }
    fm1_par_bind(0);                /* back to single core */
}

long jobs(void) { return g_jobs; }
long ran(void)  { return g_ran; }
long lost(void) { return g_lost; }
int  held(void) { return g_held; }

const char *name(Mode m)
{
    switch (m) {
    case PAR_REFUSE: return "REFUSE";
    case PAR_INLINE: return "INLINE";
    case PAR_THREAD: return "THREAD";
    case PAR_CHAOS:  return "CHAOS";
    default:         return "LOSE";
    }
}

}  // namespace fm1par
