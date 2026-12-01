/* SPDX-License-Identifier: MIT
 *
 * Linker script for the Braids cycle probe.
 *
 * Derived from references/fm1-emu/probes/harness/probe.ld (MIT, Joakim
 * Eriksson), with one addition: symbols around .data and its load address.
 *
 * WHY. The upstream probe script places .data in RAM with a load address in
 * XIP, but the probe crt0 never copies it -- upstream's probes are plain C
 * with no initialised globals, so it never mattered. Braids is C++ and its
 * dispatch tables are initialised data:
 *
 *   AnalogOscillator::fn_table_    0x48 bytes
 *   DigitalOscillator::fn_table_  0x118 bytes
 *   MacroOscillator::fn_table_    0x180 bytes
 *
 * Without the copy those read as zeros and Render() jumps to 0x00000000.
 * (A real firmware's crt0 does this copy; see Dinghy's.)
 */
/* RAM starts ABOVE the results block, not 32 KiB below it.
 *
 * probes/harness/probe.h hardcodes RESULTS at 0x01C10000, and the upstream
 * region began at 0x01C08000 -- fine for upstream's probes, which hold a few
 * hundred bytes of state. probe_drone.cc holds four BraidsVoice objects at
 * 17,152 B each and ran its .bss 56 KB past RESULTS, so the probe wrote its
 * own pass/fail verdict on top of its own DSP state and still reported
 * "0 failures". The cycle counts survived (those come from the emulator's
 * instruction counter at the halt breakpoint, not from RESULTS) but the
 * self-check did not.
 *
 * Starting above RESULTS makes the collision impossible at any .bss size
 * rather than merely unlikely. The probe no longer mirrors the firmware's RAM
 * layout, which costs nothing: it is not the firmware, and nothing it
 * measures depends on its own addresses. */
MEMORY
{
    XIP (rx)  : ORIGIN = 0x02000120, LENGTH = 0x40000
    /* Up to the user stack's guard band at 0x01C74000 (firmware/app.ld), so
     * the probe can hold what the firmware holds. It could not: the engine's
     * FX lines grew to 128 KiB when the rack learned to delay, and the probe
     * overflowed this region by 34 KiB -- which reads as "FAILED" on every
     * row of the cycle table and looks like a broken engine rather than a
     * short linker script. The harness crt0 sets sp = 0x01C7A000 and the
     * stack grows down, so 24 KiB is left clear below it. */
    RAM (rwx) : ORIGIN = 0x01C10040, LENGTH = 0x63FC0
}
SECTIONS
{
    .text : { KEEP(*(.text.crt0)) *(.text*) *(.rodata*) . = ALIGN(4); } > XIP

    .data : {
        . = ALIGN(4);
        _data_start = .;
        *(.data*) *(.sdata*)

        /* GLOBAL CONSTRUCTORS, AND THEY WERE AN ORPHAN SECTION UNTIL NOW.
         *
         * Nothing here claimed .ctors, so the linker placed it after .data
         * on its own: inside the RAM region, but OUTSIDE _data_start.._data_end
         * and outside .bss. So it was neither loaded from flash nor zeroed --
         * it was whatever the RAM happened to hold -- and crt0 never ran it
         * either. Braids has no global constructors and never noticed. Plaits'
         * two RESONATOR engines have one each: `modal` halted with "core 0
         * jumped to 0x00000000" and `string` ran on an unconstructed object
         * and produced a number anyway, which is the worse of the two
         * failures.
         *
         * Claimed INSIDE .data so the probe's existing copy loop carries it,
         * with bounds so the probe can run them. */
        . = ALIGN(4);
        _ctors_start = .;
        KEEP(*(SORT(.ctors*)))
        _ctors_end = .;
        . = ALIGN(4);
        _init_array_start = .;
        KEEP(*(SORT(.init_array*)))
        _init_array_end = .;

        . = ALIGN(4);
        _data_end = .;
    } > RAM AT > XIP
    _data_load = LOADADDR(.data);

    .bss (NOLOAD) : {
        . = ALIGN(4);
        _bss_start = .;
        *(.bss*) *(.sbss*) *(COMMON)
        . = ALIGN(4);
        _bss_end = .;
    } > RAM

    /DISCARD/ : { *(.comment) *(.note*) }
}

/* Ties the RAM origin above to the RESULTS address in probes/harness/probe.h.
 * The overlap is structural now rather than a size limit, so this only fires
 * if someone moves ORIGIN back down -- which is exactly how it happened the
 * first time. */
ASSERT(_data_start >= 0x01C10040,
       "probe RAM must start above the RESULTS block at 0x01C10000")
