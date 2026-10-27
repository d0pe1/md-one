/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* ST7789-class 240x240 panel on SPI1: PC9 CLK, PC10 DO, PC7 CS, PC8 D/C,
 * backlight PA2 active low. Polled DMA transfers; every source buffer must be
 * in RAM. A pixel transfer is left running (lcd_busy): the next LCD access, or
 * a write to its source buffer (lcd_sync), waits for it, so the main loop works
 * while the last strip of a frame goes out. */
/* pins and SPI1: hal/fm1_lcd_hw.h */
#ifndef LCD_BAUD
#define LCD_BAUD 4u                /* lsb/(BAUD+1): 4 = 12 MHz */
#endif

static uint8_t lcd_small[64];
static uint8_t lcd_busy;           /* a lcd_data DMA may still run; CS is low */

static void lcd_spin(uint32_t n)
{
    for (volatile uint32_t i = 0; i < n; i++)
        ;
}

/* Armed only while the main loop is painting (drone.c). A page repaint is
 * thirty to fifty transfers, and the main loop is also the ONLY thing that
 * drains the MIDI queue and reads the encoders -- so without this the
 * instrument stops listening for the length of a repaint, which is what
 * made turning a knob feel like it interrupted the whole device.
 *
 * It is called with a DMA already running, which is what makes it free: the
 * servicing happens while those pixels go out, in time the CPU otherwise
 * spends spinning in fm1_lcd_wait.
 *
 * This is a stopgap in the shape of the real answer. The vendor SDK
 * (references/mvave-sdk/x/app/screen.c) paints in 16-row bands, tracks which
 * are dirty, draws from a snapshot of the engine state, and time-boxes a
 * flush to 4 ms before returning to the main loop. That is where this is
 * going; until then, yielding at the one place we block buys most of it.
 *
 * The hook must never draw. The bus is mid-transfer here, and lcd_busy
 * guards the hardware, not reentrancy. */
static void (*lcd_yield_fn)(void);

static void lcd_sync(void)          /* finish the running transfer (before touching its buffer) */
{
    if (!lcd_busy)
        return;
    if (lcd_yield_fn) {
        WHERE(W_LCD_YIELD);
        lcd_yield_fn();
    }
    WHERE(W_LCD_WAIT);               /* fm1_lcd_wait spins 4e6 times before giving up */
    fm1_lcd_wait();
    fm1_lcd_deselect();
    lcd_busy = 0;
    WHERE(W_LCD_SEND);
}

static void lcd_cmd(uint8_t c)
{
    lcd_sync();
    fm1_lcd_send_cmd(c);
    fm1_lcd_wait();
    fm1_lcd_deselect();
}

/* --- the longest a transfer may be IS the longest we may go deaf ----------
 *
 * lcd_sync runs the yield hook ONCE PER TRANSFER, and it runs it at the
 * START of the wait -- so the CPU then spins out the whole of that transfer
 * with nothing draining MIDI and nothing reading the encoders. The yield
 * rate is the transfer rate, not a time, and the worst MIDI gap is simply
 * the largest single lcd_data plus the CPU work either side of it.
 *
 * This was first fixed per call site, by banding the three tall canvases in
 * ui.c at eight rows. It left the measured gap at 5.555 ms, idle, on the
 * boot page, because the cap was put where someone had noticed the problem
 * rather than where transfers are made: HOME's CPU/REC rows are 234 x 16
 * text cells, one lcd_data of 7488 bytes (4.99 ms at 12 MHz), repainted
 * twenty times a second by ui_tick, and no band ever touched them.
 *
 * So the cap lives here instead, on every transfer on every path -- the
 * header, the knob row, the meters, the scope, the boot splash, and the
 * next drawing routine, which does not have to know about any of this.
 *
 * 1024 bytes is 1024 / 1.5 MB/s = 683 us. There is no point going much
 * below that: the other half of a gap is the CPU building the next cell
 * (cv_begin's clear plus cv_text), which measures ~0.56 ms and is not
 * shortened by splitting the SPI side further.
 *
 * The panel does not mind being fed a window in pieces -- lcd_fill has
 * always done exactly this, one row per transfer with CS toggling between
 * them. The last chunk is still left running, so lcd_data keeps its
 * contract: the caller gets the bus back before the pixels have landed. */
#ifndef LCD_CHUNK
#define LCD_CHUNK 1024u
#endif

static void lcd_data(const void *p, uint32_t n)
{
    const uint8_t *q = (const uint8_t *)p;

    if (!n)
        return;                    /* SPI_CNT = 0 never completes */
    while (n) {
        uint32_t m = n > LCD_CHUNK ? LCD_CHUNK : n;
        lcd_sync();
        fm1_lcd_send_data(q, m);
        lcd_busy = 1;              /* completed by lcd_sync */
        q += m;
        n -= m;
    }
}

static void lcd_window(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1)
{
    lcd_sync();
    lcd_small[0] = (uint8_t)(x0 >> 8);
    lcd_small[1] = (uint8_t)x0;
    lcd_small[2] = (uint8_t)(x1 >> 8);
    lcd_small[3] = (uint8_t)x1;
    lcd_cmd(0x2A);
    lcd_data(lcd_small, 4);
    lcd_small[4] = (uint8_t)(y0 >> 8);       /* own bytes: the x transfer may still read [0..3] */
    lcd_small[5] = (uint8_t)y0;
    lcd_small[6] = (uint8_t)(y1 >> 8);
    lcd_small[7] = (uint8_t)y1;
    lcd_cmd(0x2B);
    lcd_data(lcd_small + 4, 4);
    lcd_cmd(0x2C);
}

static uint16_t lcd_fillbuf[240];

static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint16_t c)
{
    uint32_t i, n, k, sw = (uint16_t)((c >> 8) | (c << 8));
    if (!w || !h || x >= 240u || y >= 240u)
        return;
    if (x + w > 240u)
        w = 240u - x;
    if (y + h > 240u)
        h = 240u - y;
    lcd_sync();
    k = 240u / w * w;                       /* whole rows per transfer (narrow fills: one DMA) */
    for (i = 0; i < k; i++)
        lcd_fillbuf[i] = (uint16_t)sw;
    lcd_window(x, y, x + w - 1u, y + h - 1u);
    for (n = w * h; n; n -= k) {
        if (k > n)
            k = n;
        lcd_data(lcd_fillbuf, k * 2u);
    }
}

static void lcd_blit(uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *px)
{
    if (!w || !h)
        return;
    lcd_window(x, y, x + w - 1u, y + h - 1u);
    lcd_data(px, w * h * 2u);
}

/* ST7789V init: reset, then 16-bit colour, scan direction and IPS inversion;
 * voltage and gamma stay at the defaults. Format: cmd, n, n data bytes;
 * cmd 0x00 = wait (data byte: ~ms). */
static const uint8_t LCD_SEQ[] = {
    0x01, 0,                     /* SWRESET */
    0x00, 1, 150,
    0x11, 0,                     /* SLPOUT */
    0x00, 1, 120,
    0x3A, 1, 0x55,               /* COLMOD: RGB565 */
    0x36, 1, 0x00,               /* MADCTL: top-left origin, RGB order */
    0x21, 0,                     /* INVON: IPS panel */
    0x13, 0,                     /* NORON */
};

static void lcd_init(void)
{
    uint32_t r, x;
    fm1_lcd_hw_init();
    lcd_spin(2000000u);
    for (r = 0; r < sizeof LCD_SEQ; r += 2u + LCD_SEQ[r + 1u]) {
        if (LCD_SEQ[r] == 0x00u) {                       /* pseudo command: wait */
            lcd_spin(LCD_SEQ[r + 2u] * 25000u);          /* ~1 ms per unit (lcd_spin(3000000) ~ 120 ms) */
            continue;
        }
        lcd_cmd(LCD_SEQ[r]);
        for (x = 0; x < LCD_SEQ[r + 1u]; x++)
            lcd_small[x] = LCD_SEQ[r + 2u + x];
        if (LCD_SEQ[r + 1u])
            lcd_data(lcd_small, LCD_SEQ[r + 1u]);
    }
    fm1_lcd_baud(LCD_BAUD);
    lcd_fill(0, 0, 240, 240, 0);
    lcd_cmd(0x29);
}
