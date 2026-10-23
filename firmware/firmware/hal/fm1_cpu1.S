/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Charles Vestal (X0X 1.0.5, github.com/charlesvestal/fm1-x0x,
 * GPL-3.0: hal/fm1_cpu1.S), by way of Felucca 1.6.1 (Leo Kuroshita, Hügelton
 * Instruments, GPL-3.0) -- the platform this firmware is built on. Brought in
 * unchanged but for this notice.
 *
 * MD-One's firmware/ is GPL-3.0, so this is a permitted borrow; dsp/ is MIT
 * and must never see a line of it. See docs/LICENSE_REGISTER.md. */
/* The AC79's second core: its entry, as the AC79 SDK's cpu.a/startup.S.o (and
 * Melodee's dual-core audio) have it -- interrupts off, no interrupt
 * configuration, its own user and supervisor stacks, then out of the start-up
 * interrupt into fm1_c1_main (which lives in RAM, fm1_cpu1.h) and never
 * returns. fm1_cpu1_start() puts this address in the word the chip starts
 * core 1 from, 0x01C7FFF8. */
	.section .text.cpu1,"ax",@progbits
	.balign 4
	.globl fm1_c1_entry
fm1_c1_entry:
	cli
	r1 = fm1_c1_trace	/* a breadcrumb: core 1 reached its entry */
	r2 = 0xC1000001
	[r1 + 0] = r2
	icfg = 0
	usp = _c1_ustack_top
	sp = _c1_sstack_top
	ssp = _c1_sstack_top
	reti = fm1_c1_main
	rti

	/* Plain .bss: it lands in the RAM region with everything else, which
	 * has 65 KB spare here. SLOOP had to invent a .lowram section for
	 * these because its RAM region was full; ours is not. */
	.section .bss.c1stack,"aw",@nobits
	.balign 8
	.globl _c1_ustack
_c1_ustack:			/* after rti the core runs on this one */
	.space 4096		/* FM1_C1_STACK_WORDS in fm1_cpu1.h */
_c1_ustack_top:
_c1_sstack:			/* exceptions only: this core takes no interrupts */
	.space 256
	.globl _c1_sstack_top
_c1_sstack_top:
