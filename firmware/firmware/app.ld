/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Felucca memory map.
 * Code + constants execute in place from XIP (app.bin offset 0 = 0x02000120).
 * 0x01C00000..0x01C06000 holds .ram_text (code that must run while the flash
 * is busy: the flash driver); 0x01C06000..0x01C08000 stays for RAM-run debug.
 * RAM  : .data/.bss (96 KiB)
 * POOL : big zero-initialised buffers (FX lines, canvases), section .pool
 * STACKS with 256-byte guard bands; NOINIT survives resets and UBOOT entry.
 * 0x01C7FD50.. is reserved: boot_info, boot-state mailbox, vector table. */
MEMORY
{
    XIP    (rx)  : ORIGIN = 0x02000120, LENGTH = 0x8DFBC
    /* 48 KiB, up from 24: it holds the flash driver AND the audio path now.
     * RAM gives up the 16 KiB, which it was not using -- .data and .bss
     * come to 16 KiB of the 96 it had. */
    RAMTEXT (rwx): ORIGIN = 0x01C00000, LENGTH = 0xC000
    RAM    (rwx) : ORIGIN = 0x01C0C000, LENGTH = 80K
    POOL   (rw)  : ORIGIN = 0x01C20000, LENGTH = 0x54000
    NOINIT (rw)  : ORIGIN = 0x01C7C000, LENGTH = 0x3D50
}
SECTIONS
{
    /* --- the audio path runs from RAM ------------------------------------
     *
     * The vendor's own engine does this -- every hot function in the stock
     * synth carries __attribute__((section(".volatile_ram_code"))) -- and
     * ours executed from XIP, fetching every instruction over SPI. That is
     * the most likely explanation for the ~1.96x the device costs over the
     * emulator's instruction count.
     *
     * By OBJECT rather than by attribute, so no source file needs a
     * decoration it would then have to keep in sync. EXCLUDE_FILE keeps
     * .text from claiming them first; script order cannot be used for that
     * because .text must stay at the head of XIP, where crt0 has to be.
     *
     * .rodata comes too, and that is half the point: fm1_drone.o carries
     * 7,940 B of tables -- the TPT tan curve, the sine, the LFO, envelope,
     * crush and pan tables -- read on every sample. Moving the code and
     * leaving those in flash would capture perhaps half the win.
     *
     * NOT moved: digital_oscillator.o (18 KB) and resources.o's 55 KB of
     * wavetables. They do not fit, and TRIPLE_SAW does not read them --
     * analog_oscillator.o has no rodata at all, it computes. The digital
     * shapes stay on the slow path.
     *
     * Separate from .ram_text, which must keep its no-calls rule: that one
     * runs while the flash is being written and may not call into XIP. The
     * audio path has no such constraint; it only wants to be fast.
     */
    /* The exclusion list is spelled out twice and must match .fast_text
     * below. A linker script is not preprocessed, so there is no way to
     * name it once -- and a file that appears here but not there silently
     * keeps running from flash. */
    .text : {
        KEEP(*(.text.crt0))
        *(EXCLUDE_FILE(*fm1_drone.o *fm1_drone_c.o *fm1_braids.o
                       *macro_oscillator.o *analog_oscillator.o) .text*)
        *(EXCLUDE_FILE(*fm1_drone.o *fm1_drone_c.o *fm1_braids.o
                       *macro_oscillator.o *analog_oscillator.o) .rodata*)
        . = ALIGN(4); _etext = .;
    } > XIP
    .ram_text : { _rt_start = .; KEEP(*(.ram_text*)) . = ALIGN(4); _rt_end = .; } > RAMTEXT AT > XIP
    _rt_load = LOADADDR(.ram_text);
    .fast_text : {
        . = ALIGN(4); _ft_start = .;
        *fm1_drone.o(.text* .rodata*)
        *fm1_drone_c.o(.text* .rodata*)
        *fm1_braids.o(.text* .rodata*)
        *macro_oscillator.o(.text* .rodata*)
        *analog_oscillator.o(.text* .rodata*)
        . = ALIGN(4); _ft_end = .;
    } > RAMTEXT AT > XIP
    _ft_load = LOADADDR(.fast_text);
    .data : { . = ALIGN(4); _data_start = .; *(.data*) *(.sdata*) . = ALIGN(4); _data_end = .; } > RAM AT > XIP
    _data_load = LOADADDR(.data);
    .bss (NOLOAD) : { _bss_start = .; *(.bss*) *(.sbss*) *(COMMON) . = ALIGN(4); _bss_end = .; } > RAM
    .pool (NOLOAD) : { _pool_start = .; *(.pool*) . = ALIGN(4); _pool_end = .; } > POOL
    .noinit (NOLOAD) : { *(.noinit*) } > NOINIT
    _guard0 = 0x01C74000; _ustack_lo = 0x01C74100; _ustack_top = 0x01C7A000;
    _guard1 = 0x01C7A000; _sstack_lo = 0x01C7A100; _sstack_top = 0x01C7C000;
    /DISCARD/ : { *(.comment) *(.note*) }
}
