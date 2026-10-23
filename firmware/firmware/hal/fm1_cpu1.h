/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Charles Vestal (X0X 1.0.5, github.com/charlesvestal/fm1-x0x,
 * GPL-3.0: hal/fm1_cpu1.h), with Melodee's device findings (Kerem Kilic,
 * github.com/keremimo/melodee) and Jangada's hardening (zednaked,
 * github.com/zednaked/jangada), by way of Felucca 1.6.1 (Leo Kuroshita,
 * Hügelton Instruments, GPL-3.0) -- the platform this firmware is built on.
 *
 * MD-One's firmware/ is GPL-3.0, so this is a permitted borrow; dsp/ is MIT
 * and must never see a line of it. See docs/LICENSE_REGISTER.md.
 *
 * BORROWED RATHER THAN DERIVED, deliberately. Four separate projects found
 * these details on real hardware over months, and three of them are things
 * no datasheet states and no emulator reproduces: the C1_CON register, the
 * ROM boot that the PC limits refuse, and the units whose core 1 cannot be
 * trusted at all. Re-deriving this would have meant finding them again with
 * the owner's only device.
 *
 * ---------------------------------------------------------------------
 *
 * START (the AC79 SDK's EnableOtherCpu):
 *   1. core 1's interrupt bank off (0x1EEF300.., core 0's is 0x1EEF100)
 *   2. its entry address into the word at 0x01C7FFF8
 *   3. bit 3 of 0x10008 HELD while it starts, restored after
 *   4. C1_CON (0x1EEE004) bit 3 set (enabled), bit 1 cleared (out of hold)
 *   5. poll for it to report in, 20 ms off TIMER4
 * It boots through the chip's ROM, which the PC limits refuse, so they are
 * open until it has reported in from fm1_c1_main -- fm1_guard_pc_open(),
 * the CALLER's job. Hold is bit 1 set, then bit 3 cleared (fm1_cpu1_halt,
 * fm1_sys.h).
 *
 * WORK: one job at a time, a function and an argument. Core 0 hands it over
 * (mb.job) and waits for it (mb.done), single writer each way, csync around
 * each -- THE CORES SHARE THE CACHES.
 *
 * UNITS THAT CANNOT RUN IT (fm1-x0x#10, measured by Jangada): on some FM-1s
 * core 1 reads words that are not in RAM -- 0x00200000 where core 0 reads 0
 * -- idle now and then, more often under load. So core 1 runs only the NEXT
 * job, and only when its check word (the function, the argument and the
 * job's number, written before the job) matches; the number it last finished
 * stays in a register rather than being re-read, because a stale function
 * read as the next job fails the check (Melodee, keremimo/melodee#21).
 * Anything else it counts (mb.bad) and leaves, and core 0 holds it at the
 * first one: one core from then on, which is slower and still correct.
 *
 * That hazard is why this firmware must never REQUIRE two cores. Everything
 * core 1 is given has to be work core 0 can do itself.
 *
 * The mailbox keeps each core's writes on cache lines of their own
 * (Jangada's layout) -- hence the padding, which is not waste.
 *
 * FLASH: the waiting loop is in RAM (.c1_text), so an idle core 1 never
 * fetches from the flash. */
#pragma once
#include <stdint.h>
#include "fm1_sys.h"                             /* FM1_C1_CON, fm1_cpu1_halt */
#if !FM1_CPU1_USED
#error "fm1_cpu1.h: built without the second core (FM1_CPU1_USED)"
#endif
#define FM1_C1_CLK (*(volatile uint32_t *)0x00010008u)
#define FM1_C1_T4 (*(volatile uint32_t *)0x10804u)       /* TIMER4, 24 MHz */
#define FM1_C1_SYNC() __asm__ volatile("csync" ::: "memory")

extern void fm1_c1_entry(void);
extern uint32_t _c1_ustack[], _c1_sstack_top[];
#define FM1_C1_STACK_WORDS (4096u / 4u)          /* fm1_cpu1.S */
#define FM1_C1_MARK 0x43314D4Bu                  /* "C1MK": how deep it has gone */
typedef struct {
    volatile uint32_t job, arg;                 /* core 0: job + 1 hands fn(arg) over */
    void (*volatile fn)(uint32_t);
    volatile uint32_t check;                    /* FM1_C1_CHECK of fn, arg and job */
    uint32_t pad0[12];
    volatile uint32_t alive, done;              /* core 1: started; the last job it finished */
    volatile uint32_t bad, bad_job, bad_done, bad_fn;   /* jobs it would not run */
    uint32_t pad1[10];
} fm1_c1_mb_t;
static fm1_c1_mb_t fm1_c1_mb __attribute__((aligned(64)));
volatile uint32_t fm1_c1_trace;                 /* breadcrumbs (fm1_cpu1.S, fm1_c1_main) */
static uint8_t fm1_c1_on;                       /* started and answering */
#define FM1_C1_CHECK(fn, arg, job) ((uint32_t)(uintptr_t)(fn) ^ (arg) ^ (job) * 0x9E3779B1u)
static uint8_t fm1_c1_gave_up;                  /* 1 = wrong job read, 2 = did not finish one */
static uint32_t fm1_c1_wait_max;                /* longest wait for a job, TIMER4 ticks */
static uint8_t fm1_c1_marked;                   /* its stack was marked */

void fm1_c1_main(void);
void __attribute__((section(".c1_text"), noreturn, used)) fm1_c1_main(void)
{
    /* Its own guards, as Melodee sets them: a stack limit in CORE 1's EMU
     * bank (core 0's is 0x1EEF0D0) spanning both its stacks less the lowest
     * 256 bytes, EMU_CON bit 2 and bits 16..20 off, bit 3 on.
     *
     * This is the answer to "the write limits are per-CPU, what does core 1
     * inherit": nothing. It has a bank of its own and must arm it itself. */
    uint32_t lo = (uint32_t)(uintptr_t)_c1_ustack + 256u;
    uint32_t hi = (uint32_t)(uintptr_t)_c1_sstack_top - 1u;
    uint32_t done, last_bad = 0xFFFFFFFFu;
    *(volatile uint32_t *)0x1EEF2D8u = hi;
    *(volatile uint32_t *)0x1EEF2DCu = lo;
    *(volatile uint32_t *)0x1EEF2E0u = hi;
    *(volatile uint32_t *)0x1EEF2E4u = lo;
    *(volatile uint32_t *)0x1EEF2D0u =
        (*(volatile uint32_t *)0x1EEF2D0u & ~((1u << 2) | (0x1Fu << 16))) | (1u << 3);
    fm1_c1_trace = 0xC1000002;                  /* reached its loop */
    done = fm1_c1_mb.done;
    fm1_c1_mb.alive = 1;
    FM1_C1_SYNC();
    for (;;) {
        uint32_t j = fm1_c1_mb.job;
        FM1_C1_SYNC();
        if (j == done)
            continue;
        if (j == done + 1u) {                   /* only ever the NEXT job */
            void (*fn)(uint32_t) = fm1_c1_mb.fn;
            uint32_t arg = fm1_c1_mb.arg;
            if (fn && fm1_c1_mb.check == FM1_C1_CHECK(fn, arg, j)) {
                fn(arg);                        /* the work itself runs from flash */
                done = j;
                FM1_C1_SYNC();
                fm1_c1_mb.done = j;
                FM1_C1_SYNC();
                continue;
            }
            fm1_c1_mb.bad_fn = (uint32_t)(uintptr_t)fn;
        }
        if (j != last_bad) {                    /* each wrong value once */
            last_bad = j;
            fm1_c1_mb.bad_job = j;
            fm1_c1_mb.bad_done = done;
            FM1_C1_SYNC();
            fm1_c1_mb.bad++;
            FM1_C1_SYNC();
        }
    }
}

static void fm1_cpu1_hold(void)
{
    fm1_cpu1_halt();                            /* fm1_sys.h: registers only */
    fm1_c1_on = 0;
}

/* 0 = core 1 runs and answered; else it is held again.
 *
 * THE CALLER MUST HAVE OPENED THE PC LIMITS (fm1_guard_pc_open) and left the
 * top of RAM writable -- core 1 boots through the ROM and its entry word
 * lives at 0x01C7FFF8, inside the region fm1_guard_lock_top() protects. */
static int fm1_cpu1_start(void)
{
    uint32_t saved, t0, i;
    if (fm1_c1_on)
        return 0;
    fm1_cpu1_hold();
    for (i = 0; i < FM1_C1_STACK_WORDS; i++)
        _c1_ustack[i] = FM1_C1_MARK;
    fm1_c1_marked = 1;
    fm1_c1_mb.alive = 0;
    fm1_c1_trace = 0;
    fm1_c1_mb.done = fm1_c1_mb.job;
    fm1_c1_mb.fn = 0;
    FM1_C1_SYNC();
    for (i = 0; i < 32u; i++)                   /* its interrupt bank: all off */
        *(volatile uint32_t *)(0x1EEF300u + 4u * i) = 0;
    *(volatile uint32_t *)0x01C7FFF8u = (uint32_t)(uintptr_t)&fm1_c1_entry;
    saved = FM1_C1_CLK;
    FM1_C1_CLK = saved | 0x8u;                  /* held across the start */
    FM1_C1_SYNC();
    FM1_C1_CON |= 0x8u;                         /* enable */
    FM1_C1_CON &= ~0x2u;                        /* out of hold */
    t0 = FM1_C1_T4;
    while (!fm1_c1_mb.alive && FM1_C1_T4 - t0 < 24000u * 20u)   /* 20 ms */
        FM1_C1_SYNC();
    FM1_C1_CLK = saved;
    if (!fm1_c1_mb.alive) {
        fm1_cpu1_hold();
        return -1;
    }
    fm1_c1_on = 1;
    return 0;
}

/* hand core 1 a job: 1 = it took it (fm1_cpu1_wait before touching what it
 * works on) */
static inline int fm1_cpu1_run(void (*fn)(uint32_t), uint32_t arg)
{
    uint32_t job;
    if (!fm1_c1_on)
        return 0;
    job = fm1_c1_mb.job + 1u;
    fm1_c1_mb.fn = fn;
    fm1_c1_mb.arg = arg;
    fm1_c1_mb.check = FM1_C1_CHECK(fn, arg, job);
    FM1_C1_SYNC();
    fm1_c1_mb.job = job;
    FM1_C1_SYNC();
    return 1;
}

/* 0 = done; -1 = it read a wrong job or did not finish in time, and is held
 * from now on -- THE CALLER DOES THE WORK ITSELF. One glitch, then one core,
 * which is the only acceptable failure for an audio path: silence is not. */
static inline int fm1_cpu1_wait(void)
{
    uint32_t t0 = FM1_C1_T4;
    for (;;) {
        FM1_C1_SYNC();
        if (fm1_c1_mb.bad) {                    /* a unit that cannot run it */
            fm1_cpu1_hold();
            fm1_c1_gave_up = 1;
            return -1;
        }
        if (fm1_c1_mb.done == fm1_c1_mb.job) {
            if (FM1_C1_T4 - t0 > fm1_c1_wait_max)
                fm1_c1_wait_max = FM1_C1_T4 - t0;
            return 0;
        }
        if (FM1_C1_T4 - t0 > 24000u * 4u) {     /* 4 ms, as Jangada: a block
                                                 * is 5.8 ms, so this is past
                                                 * any honest stretch */
            fm1_cpu1_hold();
            fm1_c1_gave_up = 2;
            return -1;
        }
    }
}

/* bytes of core 1's stack ever used (the mark left untouched below them) */
static uint32_t fm1_cpu1_stack_used(void)
{
    uint32_t i = 0;
    if (!fm1_c1_marked)                         /* never started: none, not
                                                 * the whole unmarked stack */
        return 0;
    while (i < FM1_C1_STACK_WORDS && _c1_ustack[i] == FM1_C1_MARK)
        i++;
    return (FM1_C1_STACK_WORDS - i) * 4u;
}

/* For the screen: 0 not started, 1 running, 2 gave up on a wrong job,
 * 3 gave up on a timeout. */
static inline uint8_t fm1_cpu1_state(void)
{
    if (fm1_c1_on)      return 1u;
    if (fm1_c1_gave_up) return (uint8_t)(1u + fm1_c1_gave_up);
    return 0u;
}
