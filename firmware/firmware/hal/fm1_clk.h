/* SPDX-License-Identifier: GPL-3.0-only
 *
 * What clock is this chip actually running at? READ ONLY.
 *
 * THE ANSWER IS 360 MHz, AND THIS FILE SPENT A LONG TIME SAYING 240.
 *
 * The 240 came from FM-1-RE's note that the stock CRT calls
 * pll_clock_init(24000000, 240000000, 0, 0). Three things are wrong with
 * reading the core clock out of that call, and all three had to be found
 * before the number moved:
 *
 *   1. IT IS NEVER CALLED. FM-1-RE's own analysis has 0x020000f8 with
 *      callers=0, sitting in its own singleton component of the callgraph,
 *      disjoint from the 2000-node component rooted at the CRT. The only
 *      `call 0x020000f8` in the whole 1 MB image is inside the wrapper that
 *      wraps it, and nothing anywhere references THAT. Unreferenced vendor
 *      SDK residue, linked in and never reached.
 *
 *   2. IT IS THE WRONG PLL. 0x16A00 -- which this file used to read -- is
 *      the high-speed USB PLL. JIANT calls it FCLK_USB_CON0, hortator calls
 *      it FM1B_HUSB_CON0. The SYSTEM clock comes from PLL2 at 0x119A8 and
 *      0x119AC, and the stock clock_board_init at 0x02001B04 reads exactly
 *      those, which is what the decode below reproduces.
 *
 *   3. THE ARGUMENT IS NOT MEGAHERTZ. pll_clock_init's feedback field is
 *      target_mhz * 2 - 2, so that call asks for a 480 MHz USB VCO; the
 *      "240" is 480/2, and the disassembly stores it in the SDRAM/USB leg
 *      of the clock struct, not the SYS field.
 *
 * WHY THE OLD READ RETURNED ZERO, which this file took for a locked SFR and
 * is nothing of the kind: we never turn the USB PLL on (fm1_usb.h puts USB
 * on PLL48M), so its CON0 is legitimately 0. 0x119A0 reads 0 too, and 0 is
 * the CORRECT value for a 24 MHz part -- the stock test is
 * `(x & 0x0C000000) != 0x08000000 -> 24 MHz`. Two normal readings, read as
 * two dead registers. There is no unlock. The 0x119xx page has been
 * reachable from this firmware all along; fm1_adc.h reads 0x11900.
 *
 * AND WHY THE MIPS ARGUMENT DID NOT SAVE IT. This file used to close with
 * "199 MIPS, which at ~1.2 cycles an instruction puts the core at about
 * 240 MHz on its own". The 199 MIPS is a real measurement. The 1.2 was
 * assumed, and 199 MIPS at 1.81 CPI is 360 MHz just as readily -- on a
 * dependency chain of adds, 1.8 is the likelier of the two. The sentence
 * derived a clock from a guess about the quantity nobody had measured,
 * which is exactly what the paragraph below it warns against.
 *
 * WHAT ACTUALLY SETTLES IT, in order of how much it should be trusted:
 *
 *   - M-VAVE's own unmodified FM-1_015 package config decodes to
 *     SYS_CLK=360000000, HSB_DIV=1, LSB_DIV=2 (melodee BUILDING.md). A
 *     first-party statement of intent, not a derivation.
 *   - Device register reads on three separate units, by three projects:
 *     fm1-x0x (timed + read), melodee, JIANT. All 360.
 *   - JIANT's 360->320 switch REFUSES to run unless it finds multiplier
 *     270 at boot, and it shipped.
 *
 * NOTHING HERE WRITES, and nothing here should start. Changing the clock
 * while the CPU executes from SPI flash re-times the XIP interface
 * underneath itself. melodee shipped a 360->320 retune -- the safe
 * direction -- and bricked units into mask-ROM UBOOT behind a black
 * screen, on exactly the units whose second core is already marginal. It
 * took four releases to withdraw. We run both cores. Do not.
 */
#pragma once
#include <stdint.h>

/* The system clock tree, as the stock clock_board_init reads it. */
#define FM1_CLK_SYS_DIV (*(volatile uint32_t *)0x10008u) /* [17:16] HSB, [10:8] LSB, each n+1 */
#define FM1_CLK_CON2    (*(volatile uint32_t *)0x10014u) /* [3:0] SYS source; 6 = PLL2 VCO * 2/3 */
#define FM1_PLL_CON     (*(volatile uint32_t *)0x119A0u) /* [27:26] oscillator strap */
#define FM1_PLL2_CON0   (*(volatile uint32_t *)0x119A8u) /* [6:2] reference divider - 2 */
#define FM1_PLL2_CON1   (*(volatile uint32_t *)0x119ACu) /* [11:0] VCO multiplier - 2 */

/* THE RAW FIELDS, AND THEY ARE WHAT THE PANEL SHOWS. A decode of a register
 * that is not answering produces a plausible frequency out of zeroes -- this
 * file printed "PLL 24M" that way for months -- so the multiplier goes on
 * screen beside the derived figure. Expect 268 (-> 270) on this hardware;
 * a 0 there means believe nothing below it. */
static inline uint32_t fm1_clk_mult_raw(void) { return FM1_PLL2_CON1 & 0xFFFu; }
static inline uint32_t fm1_clk_src_raw(void)  { return FM1_CLK_CON2 & 0xFu; }

static inline uint32_t fm1_clk_osc_khz(void)
{
    return (FM1_PLL_CON & 0x0C000000u) == 0x08000000u ? 40000u : 24000u;
}

/* SYS in kHz, or 0 when the source is not one of the three PLL ratios this
 * decodes -- the other sources are fixed taps and a frequency invented for
 * one of them would be the "PLL 24M" mistake again.
 *
 * kHz throughout so none of it needs 64 bits: the widest intermediate is
 * osc_khz * mult = 24000 * 4097, which is 98 million.
 *
 * The ratio is the stock code's own: r3 = (src + 11) & 15, and for r3 < 3
 * SYS = VCO * 2 / (4 - r3). Source 6 gives r3 = 1 and the 2/3 that puts a
 * 540 MHz VCO at 360 MHz. */
static uint32_t fm1_clk_sys_khz(void)
{
    uint32_t refdiv = ((FM1_PLL2_CON0 >> 2) & 31u) + 2u;
    uint32_t mult   = (FM1_PLL2_CON1 & 0xFFFu) + 2u;
    uint32_t r3     = (fm1_clk_src_raw() + 11u) & 15u;
    uint32_t vco_khz;

    if (r3 >= 3u)
        return 0u;
    vco_khz = fm1_clk_osc_khz() * mult / refdiv;
    return vco_khz * 2u / (4u - r3);
}

/* The two bus clocks below it. LSB is the one with an independent witness:
 * lcd.c drives SPI1 at lsb/(LCD_BAUD + 1), and the panel works at the rate
 * that assumes, so LSB 60 MHz is corroborated by something outside this
 * decode. */
static uint32_t fm1_clk_hsb_khz(void)
{
    return fm1_clk_sys_khz() / (((FM1_CLK_SYS_DIV >> 16) & 3u) + 1u);
}

static uint32_t fm1_clk_lsb_khz(void)
{
    return fm1_clk_hsb_khz() / (((FM1_CLK_SYS_DIV >> 8) & 7u) + 1u);
}
