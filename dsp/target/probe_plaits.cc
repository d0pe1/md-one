/* SPDX-License-Identifier: MIT
 *
 * What does a Plaits engine cost on the real pi32v2 WITH THE FPU TURNED ON?
 *
 * docs/BRAIDS_PORT.md ruled Plaits out: wavetable at 1,567,336 instructions a
 * block, 270 MIPS required against the device's measured 204. "It links. It
 * does not run."
 *
 * THAT MEASUREMENT LINKED libcompiler_rt.a -- SOFT FLOAT. Every `+` in it was
 * a call to __addsf3, and __addsf3 disassembles out of the SDK's own library
 * at ONE HUNDRED AND THIRTY INSTRUCTIONS. __mulsf3 is 99 and __divsf3 is 111.
 * The chip has a hardware FPU and the flag to reach it was simply missing
 * (firmware/tools/build.py); with -mcpu=r3 -mfprev1 each of those becomes a
 * single instruction. The old figure was measuring the absence of a compiler
 * flag, so the verdict it produced is void until this probe replaces it.
 *
 * Built and run exactly as probe_braids.cc is, so the two are comparable:
 *   fm1-emu --bin work/probe_plaits_xip.bin --entry 0x02000120
 * which reports instructions retired at one instruction per cycle. The device
 * averages about 2.9 cycles an instruction at its real 360 MHz, so these are
 * INSTRUCTIONS and must not be read as a fraction of a cycle budget.
 *
 * Cost is isolated by building twice with different BLOCKS and subtracting,
 * so Init(), the tables and the harness cancel out:
 *
 *     per_block = (insns(BLOCKS=N) - insns(BLOCKS=0)) / N
 *
 * NO LIBM IS LINKED AND NONE IS NEEDED. Compiled with -Os the wavetable
 * engine's undefined symbols are exactly three -- its wavetable data and
 * stmlib's two pitch-ratio tables -- which is what BRAIDS_PORT.md already
 * said: Plaits calls no libm at audio rate.
 */
#include <stddef.h>
#include <stdint.h>

/* Which engine, chosen by the measuring script. The old table's three rows
 * were wavetable, virtual_analog and fm, so those are the ones to beat. */
#ifndef PLAITS_ENGINE_HEADER
#define PLAITS_ENGINE_HEADER "plaits/dsp/engine/wavetable_engine.h"
#define PLAITS_ENGINE_CLASS  WavetableEngine
#endif
#include PLAITS_ENGINE_HEADER
#include "stmlib/utils/buffer_allocator.h"

/* references/fm1-emu/probes/harness (MIT, Joakim Eriksson): RESULTS,
 * p_check(), p_done() and the crt0/linker script. */
#include "probe.h"

#ifndef BLOCKS
#define BLOCKS 64
#endif

/* PLAITS RENDERS 24 FRAMES A CALL, not 256. kMaxBlockSize in dsp.h is the
 * engine's own working-buffer bound, and the old table's "cycles / 24-frame
 * call" column is the same number. Kept so this probe and that one measure
 * the same thing. */
#define BLOCK 24

static plaits::PLAITS_ENGINE_CLASS engine;
static float out[BLOCK];
static float aux[BLOCK];

/* The engine allocates its working buffers out of this. Plaits gives its
 * whole voice 16 KiB; one engine wants a fraction of that. */
/* 16 KiB is what Plaits gives its whole voice. The modal resonator wants
 * most of it: at 8 KiB the allocator returns null, the engine stores a null
 * pointer, and the emulator halts with "core 0 jumped to 0x00000000".
 *
 * MODAL STILL HALTS THAT WAY AT 32 KiB, so its fault is NOT the arena and
 * is not understood. The other four engines measure; modal is recorded as
 * unmeasured rather than guessed at. */
static uint8_t arena[16384];

extern "C" {
void *__dso_handle = 0;
int __cxa_atexit(void (*)(void *), void *, void *) { return 0; }

/* A probe image has no libc. Deliberately naive -- Init only, never on the
 * measured path. */
void *memset(void *d, int c, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    while (n--) *p++ = (unsigned char)c;
    return d;
}
void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    while (n--) *p++ = *q++;
    return d;
}
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *p = (unsigned char *)d;
    const unsigned char *q = (const unsigned char *)s;
    if (p < q) { while (n--) *p++ = *q++; }
    else { p += n; q += n; while (n--) *--p = *--q; }
    return d;
}
}

/* This toolchain mangles `main` in C++ mode; crt0.S calls the unmangled one. */
extern "C" int main(void);

/* Placed by dsp/target/probe.ld. */
extern "C" {
extern uint32_t _data_start[], _data_end[], _data_load[];
extern uint32_t _bss_start[], _bss_end[];
/* dsp/target/probe.ld claims .ctors and .init_array inside .data now; see the
 * comment there for what they were doing before. */
extern void (*_ctors_start[])(void), (*_ctors_end[])(void);
extern void (*_init_array_start[])(void), (*_init_array_end[])(void);
}

extern "C" int main(void)
{
    /* The probe crt0 does not copy .data, and a C++ object with a vtable is
     * initialised data: without this the virtual Render() jumps to zero.
     * Same reason probe_braids.cc does it. */
    {
        uint32_t *d = _data_start;
        const uint32_t *s = _data_load;
        while (d < _data_end) *d++ = *s++;
        for (uint32_t *b = _bss_start; b < _bss_end; b++) *b = 0;
    }

    /* RUN THE GLOBAL CONSTRUCTORS. crt0 does not, and Braids never needed it;
     * Plaits' resonators do. .init_array runs forward and .ctors backward,
     * which is the convention each was defined with -- there is one entry
     * here so the order is academic, and it is written correctly anyway
     * because the next engine may have two. */
    for (void (**f)(void) = _init_array_start; f < _init_array_end; ++f)
        (*f)();
    for (void (**f)(void) = _ctors_end; f-- > _ctors_start; )
        (*f)();

    stmlib::BufferAllocator allocator(arena, sizeof arena);
    engine.Init(&allocator);

    plaits::EngineParameters p;
    p.trigger = plaits::TRIGGER_UNPATCHED;   /* free-running, as the old table */
    p.note = 48.0f;
    p.timbre = 0.5f;
    p.morph = 0.5f;
    p.harmonics = 0.5f;
    p.accent = 0.5f;

    bool enveloped = false;

    /* Accumulated into RESULTS so the render cannot be folded away. The VALUE
     * does not matter -- only that the compiler cannot prove it unused. */
    int32_t acc = 0;
    for (int b = 0; b < BLOCKS; b++) {
        engine.Render(p, out, aux, BLOCK, &enveloped);
        for (int i = 0; i < BLOCK; i++)
            acc += (int32_t)(out[i] * 32767.0f);
    }

    RESULTS[3] = (uint32_t)acc;
    RESULTS[4] = (uint32_t)BLOCKS;
    RESULTS[5] = (uint32_t)(out[0] * 32767.0f);
    p_check(1, 1);          /* one trivial test so the block is well formed */
    p_done();
    return 0;
}
