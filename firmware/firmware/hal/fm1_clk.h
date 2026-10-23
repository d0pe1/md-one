/* SPDX-License-Identifier: GPL-3.0-only
 *
 * What clock is this chip actually running at? READ ONLY.
 *
 * Every cycle figure in this repository is quoted against 240 MHz, which
 * docs/HARDWARE_ARCHITECTURE.md marks "[community]" -- hearsay. The device
 * measures 94.4 MIPS on a mixed loop, a long way short of it, and nothing
 * in this firmware or in any community firmware in references/ programs a
 * PLL. The stock app does: FM-1-RE's docs/io/01-boot.md finds its CRT
 * calling pll_clock_init(24000000, 240000000, 0, 0).
 *
 * So we run at whatever the SPL left configured, and this reads it back
 * rather than guessing. NOTHING HERE WRITES. Changing the clock while the
 * CPU executes from SPI flash re-times the XIP interface underneath
 * itself, which is why the stock sequence brackets its PLL writes with two
 * ROM calls -- and why it is not something to attempt from a prose
 * description of someone else's disassembly.
 *
 * Field layout, derived from pll_clock_init's own arithmetic as documented
 * in FM-1-RE docs/io/01-boot.md section 5.1:
 *
 *   reference divider:  r0 = (ref_hz / 1e6) << 12 - 8192
 *                       so bits 12.. hold (ref_mhz - 2)
 *   feedback divider:   r4 = ((target_mhz * 2) << 18) - 0x80000
 *                       so bits 18.. hold (target_mhz * 2 - 2)
 *
 * The default that document quotes, 0x7780000, decodes as feedback 478 ->
 * (478 + 2) / 2 = 240, the 240 MHz that call asks for. That agreement is
 * the only reason to trust the layout, so if these numbers look absurd,
 * distrust the layout before the chip.
 */
#pragma once
#include <stdint.h>

#define FM1_PLL_CON0  (*(volatile uint32_t *)0x16A00u)
#define FM1_CLK_STRAP (*(volatile uint32_t *)0x119A0u)

/* The crystal feeding the PLL. clock_board_init tests this strap and takes
 * 24 MHz unless the field reads exactly 0x08000000; the FM-1 is the 24 MHz
 * path, and TIMER4 -- which the load meter already trusts -- runs from it. */
static inline uint32_t fm1_clk_ref_mhz(void)
{
    return (FM1_CLK_STRAP & 0x0C000000u) != 0x08000000u ? 24u : 40u;
}

/* THE DERIVED FIGURE IS GONE, because it produced a number that looked
 * like a measurement and was not.
 *
 * On the device PLL_CON0 reads 0. Fed through (fb + 2) * ref / (refdiv + 2)
 * that gives 2 * 24 / 2 = exactly 24, and the panel said "PLL 24M" -- a
 * plausible-looking figure manufactured entirely out of a register that is
 * not answering. The reference strap reads 0 too, and `(0 & 0x0C000000) !=
 * 0x08000000` is true, so "REF 24M" was the same artefact wearing the
 * right answer by luck.
 *
 * TIMER4 at 0x10804 reads fine and the load meter depends on it, so SFR
 * space is reachable in general; this block specifically is not, and the
 * stock sequence does its PLL work around two ROM calls, so there is
 * probably an unlock involved. Whoever picks that up: show the RAW value
 * and derive nothing until it is non-zero.
 *
 * None of which matters for the question that prompted this. The BENCH
 * page's register-only loop measured 199 MIPS, which at ~1.2 cycles an
 * instruction puts the core at about 240 MHz on its own. The clock was
 * never the problem. */
static inline uint32_t fm1_clk_pll_raw(void) { return FM1_PLL_CON0; }
