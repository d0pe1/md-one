/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Felucca memory map.
 * Most code + constants execute in place from XIP (app.bin offset 0 =
 * 0x02000120). RAMTEXT 0x01C00000..0x01C0C000 holds three sections:
 * .ram_text, code that must run while the flash is busy (the flash driver);
 * .c1_text, the second core's waiting loop; and .fast_text, the audio path
 * -- moved off XIP because the vendor's own engine does the same. (The
 * cache is in fact 32 KB 8-way, per the AC7911B datasheet, which is why
 * that move bought only ~8%.) The three are CONTIGUOUS and in that order,
 * because the PC guard has two execution windows, one is XIP, and the other
 * has to span all three (fm1_guard.h; build.py checks it).
 * RAM  : .data/.bss (64 KiB; 80 before RAMTEXT needed the room)
 * POOL : big zero-initialised buffers (FX lines, canvases), section .pool
 * STACKS with 256-byte guard bands; NOINIT survives resets and UBOOT entry.
 * 0x01C7FD50.. is reserved: boot_info, boot-state mailbox, vector table. */
MEMORY
{
    XIP    (rx)  : ORIGIN = 0x02000120, LENGTH = 0x8DFBC
    /* 48 KiB, up from 24: it holds the flash driver AND the audio path now.
     * RAM gives up the 16 KiB, which it was not using -- .data and .bss
     * come to 16 KiB of the 96 it had. */
    /* 80 KiB, up from 64, up from 48. The same move each time and from the
     * same place: this is one contiguous SRAM from 0x01C00000 and these
     * boundaries are arithmetic, not hardware.
     *
     *   48 -> 64  the audio path, the flash driver and core 1's waiting
     *             loop came to 49,068 B of 49,152 -- eighty-four bytes
     *             from .fast_text running into .data.
     *   64 -> 80  Plaits' string left 1,732 B spare, which is not enough
     *             for another engine -- and engine code has no choice
     *             about living here: fm1_drone.o is in .fast_text, so a
     *             call out to XIP is 4 MB and R_PI32V2_LONG_JUMP_23M2
     *             cannot encode 4 MB. An object left in flash fails the
     *             LINK; it does not merely run slowly.
     *
     * RAM gives up the 16 KiB and still has room: .data + .bss is 26,204 B
     * of the 49,152 left.
     *
     * WHY THIS IS SAFE, which is the only question that matters here --
     * the first attempt at RAM execution bricked a device and three boots
     * went to recovery. The PC guard's second window is computed in
     * fm1_guard.h as _rt_start .. _ft_end, both LINKER SYMBOLS, with no
     * alignment or power-of-two constraint on either, so growing this
     * region moves _ft_end and the window follows it. The brick was not
     * caused by a region size: it was caused by that code reading _rt_end,
     * which left the audio path outside both windows. That is fixed, and
     * it is what makes resizing a boundary an ordinary edit.
     *
     * THE EMULATOR CANNOT CHECK THIS. It does not model the guard and
     * reported a clean boot throughout the brick. build.py's checks below
     * and the reasoning above are the verification; there is no third. */
    RAMTEXT (rwx): ORIGIN = 0x01C00000, LENGTH = 0x14000    /* 80 KiB */
    RAM    (rwx) : ORIGIN = 0x01C14000, LENGTH = 0x0C000    /* 48 KiB */
    POOL   (rw)  : ORIGIN = 0x01C20000, LENGTH = 0x54000
    NOINIT (rw)  : ORIGIN = 0x01C7C000, LENGTH = 0x3D50
}

/* THE REGION BOUNDS, EXPORTED, so build.py's brick checks read the numbers
 * this file sets instead of carrying their own copy.
 *
 * They had their own copy until now -- `0x01C10000` and `64 * 1024`, both
 * literals -- which is recurring bug family 12 in a place that can brick a
 * device: a bound written as a literal beside the thing it bounds. Moving
 * the boundary without moving both would have left the RAM figure reading
 * 16 KiB high and the RAMTEXT ceiling 16 KiB low -- a false overflow and a
 * false amount of room, in opposite directions, at the exact moment
 * somebody was trusting the build not to brick a device. */
_ramtext_origin = ORIGIN(RAMTEXT);
_ramtext_limit  = ORIGIN(RAMTEXT) + LENGTH(RAMTEXT);
_ram_origin     = ORIGIN(RAM);
_ram_limit      = ORIGIN(RAM) + LENGTH(RAM);
_pool_origin    = ORIGIN(POOL);
_pool_limit     = ORIGIN(POOL) + LENGTH(POOL);
SECTIONS
{
    /* --- the audio path runs from RAM ------------------------------------
     *
     * The vendor's own engine does this -- every hot function in the stock
     * synth carries __attribute__((section(".volatile_ram_code"))) -- and
     * ours executed from XIP, fetching every instruction over SPI.
     *
     * By OBJECT rather than by attribute, so no source file needs a
     * decoration it would then have to keep in sync. EXCLUDE_FILE keeps
     * .text from claiming them first; script order cannot do that job,
     * because .text must stay at the head of XIP where crt0 has to be. The
     * exclusion list is therefore spelled out twice and must match the
     * .fast_text list below -- a linker script is not preprocessed, and a
     * file named in one place but not the other silently keeps running
     * from flash.
     *
     * .rodata comes too, and that is half the point: fm1_drone.o carries
     * 7,940 B of tables -- the TPT tan curve, the sine read twice per
     * reverb sample, LFO, envelope, crush, pan -- read on every sample.
     *
     * NOT moved: digital_oscillator.o and resources.o's 55 KB of
     * wavetables. They do not fit, and TRIPLE_SAW never reads them --
     * analog_oscillator.o has no rodata at all, it computes.
     *
     * Separate from .ram_text, which keeps its no-calls rule: that one runs
     * while the flash is being written and may not call into XIP. The audio
     * path has no such constraint.
     *
     * BOTH must be inside the PC guard's second window -- see
     * fm1_guard.h. The hardware has two execution windows, one is spent on
     * XIP, and the first version of this change left .fast_text outside
     * the other. The device trapped on the audio path's first instruction
     * and the bootguard dropped it into recovery.
     */
    .text : {
        KEEP(*(.text.crt0))
        /* Boot-only code from the engine object, kept in flash although
         * everything else in that object runs from RAM: it is called from
         * fm1_cstart, which is here, and a direct jump from XIP down to
         * RAMTEXT is 4 MB -- past what the relocation can encode.
         *
         * The wildcard covers both of the engine's bind-once seams --
         * fm1_par_bind (the second core) and fm1_clock_bind (the timer the
         * engine places notes by). Anything else bound at boot belongs in
         * a .text.fm1par_* section for the same reason. */
        *fm1_drone.o(.text.fm1par*)
        *(EXCLUDE_FILE(*fm1_drone.o *fm1_drone_c.o *fm1_braids.o
                       *macro_oscillator.o *analog_oscillator.o
                       *mi_fm1_plaits.o *physical_modelling_string_voice.o
                       *physical_modelling_string.o *mi_fm1_fastmath.o) .text*)
        *(EXCLUDE_FILE(*fm1_drone.o *fm1_drone_c.o *fm1_braids.o
                       *macro_oscillator.o *analog_oscillator.o
                       *mi_fm1_plaits.o *physical_modelling_string_voice.o
                       *physical_modelling_string.o *mi_fm1_fastmath.o) .rodata*)
        . = ALIGN(4); _etext = .;
    } > XIP
    .ram_text : { _rt_start = .; KEEP(*(.ram_text*)) . = ALIGN(4); _rt_end = .; } > RAMTEXT AT > XIP
    _rt_load = LOADADDR(.ram_text);
    /* The second core's waiting loop (hal/fm1_cpu1.h fm1_c1_main), so an
     * idle core 1 never fetches from the flash.
     *
     * BETWEEN the other two, not after, and that placement is load-bearing.
     * The PC guard has exactly two execution windows; one is spent on XIP,
     * so the other must span every byte of RAM-executed code as ONE range
     * -- fm1_guard.h takes _rt_start to _ft_end. Putting .c1_text after
     * .fast_text would leave it outside that range unless the guard changed
     * too, and putting it anywhere non-contiguous cannot work at all.
     *
     * build.py checks the three are contiguous and in this order. That
     * check exists because the previous version of this problem -- the
     * audio path left outside the window -- bricked a device, and the
     * emulator reported a clean boot throughout. */
    .c1_text : { _c1_start = .; KEEP(*(.c1_text*)) . = ALIGN(4); _c1_end = .; } > RAMTEXT AT > XIP
    _c1_load = LOADADDR(.c1_text);
    .fast_text : {
        . = ALIGN(4); _ft_start = .;
        *fm1_drone.o(.text* .rodata*)
        *fm1_drone_c.o(.text* .rodata*)
        *fm1_braids.o(.text* .rodata*)
        *macro_oscillator.o(.text* .rodata*)
        *analog_oscillator.o(.text* .rodata*)
        /* Plaits' string, for the same reason and one more.
         *
         * THE SAME REASON: it is the audio path, and from XIP every
         * instruction is fetched over SPI. That bites harder here than on
         * Braids -- the whole point of this shape is that the chip has an FPU,
         * and an FP instruction stalled on a flash fetch costs what the
         * soft-float call it replaced used to.
         *
         * THE ONE MORE: it is not optional. fm1_drone.o lives here, so a call
         * from it down to XIP is 4 MB, and R_PI32V2_LONG_JUMP_23M2 cannot
         * encode 4 MB. Leaving these in flash does not merely run slowly, it
         * fails the link -- which is how this list came to include them.
         *
         * fm1_fastmath.o comes too: string.cc calls fabsf inside its sample
         * loop, and that call has exactly the same 4 MB to cross.
         *
         * NOT moved: plaits_resources.o (lut_svf_shift) and dsp_units.o (the
         * pitch-ratio tables). Both are read once per RENDER CALL rather than
         * per sample -- damping compensation and SemitonesToRatio are
         * computed outside String's sample loop -- so 3.9 KB of RAMTEXT would
         * buy one flash read every 24 samples. They stay in XIP where there
         * is room. */
        *mi_fm1_plaits.o(.text* .rodata*)
        *physical_modelling_string_voice.o(.text* .rodata*)
        *physical_modelling_string.o(.text* .rodata*)
        *mi_fm1_fastmath.o(.text* .rodata*)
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
