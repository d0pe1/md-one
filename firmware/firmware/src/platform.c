/* SPDX-License-Identifier: GPL-3.0-only */
/* Dinghy's platform: everything an FM-1 firmware needs before it can be fun, taken unchanged from
 * SLOOP / Felucca / sloopDX and wired up here. You should not need to touch this file.
 *
 *   boot + boot guard   a firmware that crashes at boot falls back to the USB rescue, then to the ROM
 *   USB rescue          OCT- held at power-on: no audio, only the updater (the web installer still works)
 *   updater             the M-UPGRADE SysEx path: the web installer / the hub can always reach the FM-1
 *   USB-MIDI            in and out (midi_get, midi_send)
 *   USB audio           the output as a class-compliant 16-bit stereo input, 44.1 or 48 kHz
 *   keys, knobs, LEDs   fm1_in.notes / buttons, fm1_input_edges, fm1_enc_take, fm1_led_key (hal/fm1_input.h)
 *   screen              240 x 240, lcd_fill, draw_text_box with FONT_S (16 px) / FONT_L (32 px) (gfx.c)
 *   settings            one 4 KiB flash sector with a CRC (settings_load / settings_save)
 *   crash screen        the PC of a fault, then a reboot
 *
 * The app (dinghy.c) includes this file first and supplies:
 *   static void app_audio(int32_t *out, uint32_t n)   audio ISR: n stereo frames, L R L R, Q15 (+-32767), out is zero
 *   static void app_main(void)                        never returns; calls platform_poll() often (every few ms)
 */
/* the panel by name: buttons (fm1_in.buttons, fm1_input_edges, fm1_led_key: bit / id), the encoders
 * (fm1_enc_take); the 27 note keys are fm1_in.notes bit 0 (F3) .. 26 (G5), LED id 14 + key */
enum { BTN_OCT_DOWN = 0, BTN_OCT_UP = 1, BTN_FX = 2, BTN_SEL = 3, BTN_ENV = 4, BTN_LFO = 5, BTN_EDIT = 6,
       BTN_GLO = 7, BTN_HOME = 8, BTN_SAVE = 9, BTN_ARP = 10, BTN_SEQ = 11, BTN_PLAY = 12, BTN_REC = 13 };
enum { ENC_SELECT = 0, ENC_ALGORITHM = 1, ENC_KNOB1 = 2, ENC_KNOB2 = 3, ENC_KNOB3 = 4, ENC_KNOB4 = 5, ENC_PRESETS = 6 };
#define KEY_LED(k) (14u + (k))

#ifdef DINGHY_HOST
#include "../../tests/host.c"                  /* on a computer: a fake FM-1 (tests/host.c) */
#else
#include <stdint.h>
#include "fm1_time.h"
#include "fm1_clk.h"
#include "fm1_sys.h"
#include "fm1_irq.h"
#include "fm1_guard.h"
#include "fm1_cpu1.h"                           /* the second core (hal/) */
#include "../../../dsp/shared/fm1_par.h"   /* the engine's worker seam (MIT) */
#include "../../../dsp/shared/fm1_clock.h" /* and its clock seam (MIT) */
#include "fm1_input.h"
#include "fm1_timer.h"
#include "fm1_lcd_hw.h"
#include "fm1_audio.h"
#include "fm1_adc.h"
#include "bootguard.h"

#ifndef APP_NAME
#define APP_NAME "DINGHY"
#endif
#ifndef FELUCCA_ID
#define FELUCCA_ID "FM-1_990"                   /* package identity: 99N = Dinghy build N (tools/build.py) */
#endif
#ifndef APP_VER
#define APP_VER "0.0"
#endif

bootguard_t bootguard __attribute__((section(".noinit")));
static volatile uint32_t fm1_ms;                /* milliseconds since power-on (TIMER5) */

/* ---- WHERE WAS THE CPU WHEN THE PANEL STOPPED? ---------------------------
 *
 * t5_gap_peak says the 10 kHz tick once stood still for 17.5 ms. It cannot
 * say what was running, and every explanation for a stall that long is a
 * different fix: a `cli` held too long, a spin on a peripheral that stopped
 * answering, or a wait on the second core. Reasoning from the source narrowed
 * it to three files and stopped there, which is where a breadcrumb earns its
 * two words of RAM.
 *
 * TWO crumbs, not one. The audio ISR runs every 5.8 ms and would otherwise
 * overwrite the main loop's answer before the late tick arrived, so the ISR
 * keeps its own and clears it on the way out. A latched pair of (main, isr)
 * therefore reads as "the main loop was here, and it was / was not inside a
 * render at the time".
 *
 * One plain store each, no barrier and no lock: a crumb that is one step
 * stale still names the right function, and anything stronger would cost more
 * than the thing being measured. */
static volatile uint32_t fm1_where;             /* main loop / non-ISR */
static volatile uint32_t fm1_where_i;           /* inside the audio ISR */
#define WHERE(x) (fm1_where = (x))
#define WHERE_I(x) (fm1_where_i = (x))
enum {                                          /* main-loop crumbs */
    W_NONE = 0,
    W_POLL_WDT = 1, W_POLL_USB, W_POLL_BRIDGE, W_POLL_OTA, W_POLL_ADC,
    W_MAIN_TOP = 10, W_MAIN_KEYS, W_MAIN_BTN, W_MAIN_PUMP, W_MAIN_LED,
    W_MAIN_KEYROW, W_MAIN_DRAW, W_MAIN_TICK, W_MAIN_SAVE,
    W_LCD_YIELD = 20, W_LCD_WAIT, W_LCD_SEND, W_CV_FILL,
    W_FL_ERASE = 30, W_FL_PROG, W_FL_READ, W_FL_JEDEC
};
enum {                                          /* audio-ISR crumbs */
    WI_NONE = 0, WI_CLEAR = 1, WI_RENDER, WI_C1RUN, WI_C1WAIT, WI_MASTER, WI_TAIL
};

#define RING_PUBLISH() __asm__ volatile("" ::: "memory")
#include "libc.c"
#include "lcd.c"
#define CV_MAX (240u * 64u)                     /* the biggest text box drawn at once */
#include "gfx.c"

#define FS 44100u                               /* the sample rate */
#define HALF_FRAMES 256u                        /* I2S half buffer: 5.8 ms (as sloopDX: the USB audio band is set for it) */
#define HALF_WORDS (HALF_FRAMES * 2u)
#define FELUCCA_OTA 1
#define FELUCCA_CDC 0
#define FELUCCA_UAC 1
#define FELUCCA_UART 0
#include "usb.c"

/* ---- flash: read anywhere; erase / program only the update's staging area and the settings sector */
#define SETTINGS_AT 0x000FC000u                 /* one 4 KiB sector of Felucca's globals area */
#define FL_RANGE_OK(off, n) (FL_IN(off, n, FL_OTA_LO, FL_OTA_HI) || FL_IN(off, n, SETTINGS_AT, SETTINGS_AT + 0x1000u))
#include "fm1_flash.h"
static uint8_t flash_ok;
static int st_read(uint32_t off, void *dst, uint32_t n)
{
    uint8_t *d = dst;
    while (n) {
        uint32_t k = n > 256u ? 256u : n, f;
        int rc;
        WHERE(W_FL_READ);
        f = irq_save();
        rc = FL_FAR(fl_read_ram)(off, d, k);
        irq_restore(f);
        WHERE(W_NONE);
        if (rc)
            return rc;
        off += k;
        d += k;
        n -= k;
    }
    return 0;
}

static uint8_t recovery_active;
#define OTA_IDENTITY (recovery_active ? "FM-1_000" : FELUCCA_ID)
#include "ota.c"
static void recovery_poll(void);
static uint32_t ota_now_ms(void) { return fm1_ms; }
static void ota_idle(void)
{
    fm1_wdt_feed();
    if (recovery_active) recovery_poll();
}
static int ota_in_area(uint32_t off, uint32_t n) { return FL_IN(off, n, OTA_AREA, OTA_AREA + OTA_AREA_LEN); }
static int ota_erase(uint32_t off)
{
    uint32_t took;
    if (!ota_in_area(off, 0x1000u) || (off & 0xFFFu))
        return -8;
    return fl_erase4k(off, &took);
}
static int ota_prog(uint32_t off, const void *p, uint32_t n)
{
    if (!ota_in_area(off, n))
        return -8;
    return fl_write(off, p, n);
}
static int ota_fread(uint32_t off, void *p, uint32_t n) { return st_read(off, p, n); }
static void ota_show(uint32_t step, int32_t code)
{
    static const char *const STEP[] = {"", "PACKAGE", "CHECK HEAD", "LOADER", "CONFIRM", "RESTART"};
    if (recovery_active) return;
    lcd_fill(0, 0, 240, 240, C_BLACK);
    draw_text_box(0, 92, 240, &FONT_S, "UPDATE", C_WHITE, 1);
    if (step < 9u)
        draw_text_box(0, 124, 240, &FONT_S, STEP[step < 6u ? step : 0], C_WHITE, 1);
    else
        draw_text_box(0, 124, 240, &FONT_S, code == 1 ? "DRY RUN OK" : "FAILED", C_WHITE, 1);
}
static void ota_commit(const uint8_t *parm)
{
    bootguard_clear(&bootguard);
    usb_detach();
    fm1_delay_ms(30);
    fm1_enter_update(parm);
}
#include "recovery.c"

/* ---- settings: [magic][length][crc32] then the bytes; settings_save erases the sector (~50 ms with
 * the interrupts off: the sound drops out), so save when nothing plays, not on every knob step */
#define SETTINGS_MAGIC 0x59474E44u              /* "DNGY" */

/* The sector is 4 KiB and is erased in full on every save, so the only thing
 * that ever bounded a saved blob to 256 bytes was this staging buffer. MD-One
 * ran into it: a patch is 4 x 42 voice parameters plus 25 globals, and the
 * modulation matrix adds 18 more per voice -- 274 bytes, past the old cap for
 * the sake of a buffer size.
 *
 * 2 KiB leaves room for the patch to keep growing and for more than one of
 * them later (UX_DESIGN section 10.4), while staying well inside the sector:
 * the 12-byte header puts the hard ceiling at 4084. */
#define SETTINGS_MAX 2048u
static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu, k;
    while (n--) {
        c ^= *p++;
        for (k = 0; k < 8u; k++)
            c = c & 1u ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return ~c;
}
static int settings_load(void *p, uint32_t n)   /* 0: loaded; else p is untouched */
{
    static uint8_t buf[SETTINGS_MAX];
    uint32_t h[3];
    if (!flash_ok || n > sizeof buf || st_read(SETTINGS_AT, h, sizeof h) || h[0] != SETTINGS_MAGIC || h[1] != n)
        return -1;
    if (st_read(SETTINGS_AT + sizeof h, buf, n) || crc32(buf, n) != h[2])
        return -1;
    memcpy(p, buf, n);
    return 0;
}
/* HOW LONG THE SOUND IS ACTUALLY GONE FOR, measured rather than quoted.
 *
 * The comment above says "~50 ms with the interrupts off" and nothing in the
 * firmware has ever checked it. It matters to the tick, not to the eye: every
 * one of these milliseconds is a millisecond in which neither the audio ISR
 * nor the 10 kHz tick can run, so a save is worth exactly its own length in
 * dropped blocks.
 *
 * The erase is timed separately from the writes because they are different
 * costs with different fixes -- the erase is one unsplittable hardware
 * operation, the writes are nine page programs that could be released
 * between. */
static uint32_t st_saves;               /* settings_save calls since the clear */
static uint32_t st_erase_us;            /* the last sector erase, microseconds */
static uint32_t st_prog_us;             /* the last save's page programs, together */
static uint32_t st_save_ticks;          /* the whole last call, TIMER4 ticks */

static int settings_save(const void *p, uint32_t n)   /* p in RAM, n <= SETTINGS_MAX */
{
    uint32_t h[3] = {SETTINGS_MAGIC, n, 0}, took = 0, t0, t1;
    int rc;
    if (!flash_ok || n > SETTINGS_MAX)
        return -1;
    h[2] = crc32(p, n);
    t0 = fm1_ticks();
    WHERE(W_FL_ERASE);
    rc = fl_erase4k(SETTINGS_AT, &took);
    st_erase_us = took;
    t1 = fm1_ticks();
    WHERE(W_FL_PROG);
    if (rc == 0)
        rc = fl_write(SETTINGS_AT + sizeof h, p, n);
    if (rc == 0)
        rc = fl_write(SETTINGS_AT, (const uint8_t *)h, sizeof h);  /* the header last: a cut save stays invalid */
    WHERE(W_NONE);
    st_prog_us = (fm1_ticks() - t1) / FM1_TICKS_PER_US;
    st_save_ticks = fm1_ticks() - t0;
    st_saves++;
    return rc;
}

/* ---- MIDI over USB: 4-byte USB-MIDI packets, cable 0 */
/* `when` is the 24 MHz tick the packet was RECEIVED at, or 0 if the caller
 * does not care. It is what lets the engine put a note at the sample it was
 * played on rather than at the next block boundary; see midi_in_t in usb.c
 * for why the stamp is taken in the poll and not here. */
static int midi_get_at(uint8_t *st, uint8_t *d1, uint8_t *d2, uint32_t *when)
{
    uint32_t pk;
    if (mi_r == mi_w)
        return 0;
    pk = midi_in_q[mi_r % MQ];
    if (when) *when = midi_in_t[mi_r % MQ];
    mi_r++;
    *st = (uint8_t)(pk >> 8);
    *d1 = (uint8_t)(pk >> 16);
    *d2 = (uint8_t)(pk >> 24);
    return 1;
}
static int midi_get(uint8_t *st, uint8_t *d1, uint8_t *d2)   /* 1: a message (status, data 1, data 2) */
{
    return midi_get_at(st, d1, d2, 0);
}
static void midi_send(uint32_t st, uint32_t d1, uint32_t d2)   /* from the main loop only */
{
    midi_out_event((st >> 4) | st << 8 | (d1 & 0x7Fu) << 16 | (d2 & 0x7Fu) << 24);
}

/* ---- WHAT THE AUDIO ISR IS ACTUALLY COMPETING WITH, counted ---------------
 *
 * The owner's question is an architecture question -- "shouldn't audio have
 * the power to interrupt everything else?" -- and until these five counters
 * existed there was no number anywhere in the firmware that could answer it.
 * The load figures say what the RENDER costs; none of them said what the
 * render is INTERRUPTED BY, how late it therefore starts, or whether the DMA
 * ever overtook it. Each of these is one word and each settles one of those.
 *
 *   late_blocks    the only direct evidence of a real dropout. The half the
 *                  DMA is free to read is latched before the fill and again
 *                  after it; if it moved, the DMA reached this buffer while
 *                  we were still writing it. Nothing counted this before, so
 *                  "tiny dropouts" was a report with no counter behind it.
 *   isr_entry_lag  worst ticks from the moment a 10 kHz tick SAW the ALNK0
 *                  half-pending flag set to the moment the audio ISR actually
 *                  ran. This is exactly the price of the inverted priority
 *                  and nothing else: with TIMER5 above audio it is the tail
 *                  of one tick; swap the two and it must fall to zero. A
 *                  reading that does NOT fall is a swap that did not take.
 *   t5_peak        the worst single fm1_timer5_irq, ticks. The LED glow pulse
 *                  (fm1_input.h, FM1_GLOW_NS) busy-waits inside this, so this
 *                  is where that cost becomes visible rather than argued.
 *   t5_in_audio    ticks taken while a render was in progress. t5_peak times
 *                  this is an upper bound on what the 10 kHz timer takes OUT
 *                  of a block -- the 4% claim, measured instead of estimated.
 *   t5_gap_peak    the worst interval between two 10 kHz ticks. Today that is
 *                  ~2400 ticks because TIMER5 outranks audio and never waits.
 *                  It is in the frame because it is the number that would
 *                  CONDEMN the swap: TIMER5 pending coalesces in one bit, so
 *                  below audio the key matrix stops dead for the length of a
 *                  render and this reads a whole block instead of a tick.
 *
 * All five are plain uint32_t written only in an ISR and read only from the
 * main loop, on drone.c's argument that a torn 32-bit read is not a thing on
 * this chip. They are not part of the load seqlock: none of them is paired
 * with another, so a stale one is stale on its own and says so.
 */
static uint32_t late_blocks;            /* fills the DMA overtook */
static uint32_t isr_entry_lag;          /* worst ALNK0 pending -> ISR entry, ticks */
static uint32_t t5_peak;                /* worst fm1_timer5_irq, ticks */
static uint32_t t5_in_audio;            /* 10 kHz ticks taken inside a render */
static uint32_t t5_gap_peak;            /* worst gap between two ticks, ticks */
static volatile uint8_t t5_pend_seen;   /* a tick saw audio waiting ... */
static volatile uint32_t t5_pend_t0;    /* ... at this TIMER4 reading */

/* The witness for the gap above (rev 5). A peak on its own is a number with
 * no suspect attached, and this one is 176 missed ticks: whatever did it was
 * running for milliseconds and the crumbs will still be pointing at it.
 *
 * Written for EVERY gap past a millisecond rather than only for a new peak,
 * because the peak latches once and then never moves -- so a second, different
 * cause would never be seen. Last one wins, with a count beside it, which
 * together answer "how often" and "what, most recently". */
#define T5_GAP_BIG (1000u * FM1_TICKS_PER_US)   /* 1 ms: ten missed ticks */
static uint32_t t5_gap_big;             /* gaps past a millisecond */
static uint32_t t5_gap_last;            /* the most recent one, ticks */
static uint32_t t5_gap_where;           /* fm1_where when it ended */
static uint32_t t5_gap_wisr;            /* fm1_where_i (0 = not in a render) */
static uint32_t t5_gap_ms;              /* fm1_ms when it ended */

/* ---- the timer: 10 kHz key scan, milliseconds, USB at 2 kHz. It outranks the audio ISR; nested in a
 * render it only scans, counts and feeds the USB audio stream (as sloopDX main.c) */
static volatile uint8_t in_audio;
void fm1_timer5_irq(void)
{
    static uint32_t sub, owed, last, acc;
    static uint8_t have_last;
    uint32_t t0 = fm1_ticks(), usb_due = sub % 5u == 0u, dt;
    fm1_timer5_ack();
    /* The gap is measured from the SECOND tick on. `last` starts at zero and
     * t0 does not, so the first difference is "since the timer began", which
     * is a number about boot and not about scheduling. (acc keeps the old
     * behaviour deliberately: fm1_ms has always counted from TIMER4's start
     * and every timeout in the firmware is relative, so changing it here
     * would be an unrelated change to every one of them.) */
    if (have_last) {
        dt = t0 - last;
        if (dt > t5_gap_peak)
            t5_gap_peak = dt;
        if (dt > T5_GAP_BIG) {          /* and WHO: the crumbs, before we move */
            t5_gap_big++;
            t5_gap_last = dt;
            t5_gap_where = fm1_where;
            t5_gap_wisr = fm1_where_i;
            t5_gap_ms = fm1_ms;
        }
    }
    have_last = 1;
    if (in_audio)
        t5_in_audio++;
    fm1_input_tick();
    acc += t0 - last;
    last = t0;
    while (acc >= 1000u * FM1_TICKS_PER_US) {
        acc -= 1000u * FM1_TICKS_PER_US;
        fm1_ms++;
    }
    if (usb_due)
        owed = 1;
    if (++sub == 10u)
        sub = 0;
    if (in_audio) {
        if (usb_due)
            uac_service();
    } else {
        if (owed)
            usb_poll();
        owed = 0;
        /* IS AUDIO WAITING ON US? Only asked outside a render, because the
         * half-pending bit stays set for the whole of one -- it is cleared by
         * fm1_audio_ack_half at the very end -- so inside one it would answer
         * "yes" every time and measure the render, not the delay. Outside
         * one, a set bit means the audio ISR is ready and something above it
         * is running: this tick. Stamped once per pending; the audio ISR
         * clears the flag when it finally gets in. */
        if (!t5_pend_seen && (fm1_audio_pending() & FM1_AUDIO_HALF)) {
            t5_pend_t0 = fm1_ticks();
            t5_pend_seen = 1;
        }
    }
    dt = fm1_ticks() - t0;
    if (dt > t5_peak)
        t5_peak = dt;
}
extern void isr_timer5(void);

/* ---- the sound: ALNK0 I2S, two halves; the app renders, the MASTER knob scales, Q15 -> 24 bit (-6 dBFS ceiling)
 *
 * THE DMA BUFFER IS WRITTEN ONCE PER BLOCK, AND THAT IS THE WHOLE POINT.
 *
 * It used to be written four times: zeroed, accumulated into by the engine,
 * scaled and clipped, and finally shifted up seven places into the 24-bit
 * left-justified form the codec reads. Between the engine's last store and
 * that last pass -- two full sweeps of 512 words -- every word in the buffer
 * held a value 128 TIMES TOO QUIET. The DMA is free-running and there is no
 * page flip; a block that overruns its deadline by d therefore hands the
 * codec roughly d / 11.3 us words of near-silence before the writer catches
 * up again (the shift runs ~190x faster than the DMA reads, so it only ever
 * loses the first few). A handful of near-silent samples, several times a
 * second, is precisely the reported fault: "literally only single samples
 * here and there", worse when the screen is repainting -- which is when a
 * block is most likely to overrun.
 *
 * So the engine renders into rbuf and ONE pass turns a block into the final
 * words of abuf. Two things follow, and the second is the one that matters:
 *
 *   the ISR's tail is two sweeps shorter, so an overrun is two sweeps
 *   smaller -- the shift now begins where the master pass used to; and
 *
 *   abuf NEVER HOLDS A VALUE THAT IS NOT FINAL. At every instant each word
 *   is either this block's audio or the last one's. An overrun that used to
 *   cost a full-depth drop to 1/128 now costs a few stale samples, and
 *   stale audio is CLOSE to current audio whenever the signal is slower than
 *   the sample rate, which is nearly always. The failure stops being an
 *   audible hole and becomes a small discontinuity.
 *
 * 2 KiB of .bss for rbuf, in a 64 KiB region that uses about 21.
 */
static int32_t abuf[2u * HALF_WORDS] __attribute__((aligned(4)));
static int32_t rbuf[HALF_WORDS] __attribute__((aligned(4)));
static volatile int32_t master_q12 = 2048;
static void app_audio(int32_t *out, uint32_t n);
static void app_main(void);
/* FM-Bridge (src/bridge.c, pulled in by the application). It takes only the
 * SysEx frames addressed to it and leaves every other one where it lies, so
 * it can sit ahead of ota_service without ever taking the installer's. */
static void bridge_poll(void);

void fm1_alnk0_irq(void)                       /* via isr_alnk0 (hal/fm1_isr.S) */
{
    uint8_t p;
    in_audio = 1;
    /* How long audio waited for whatever outranks it. Read first, before any
     * work of ours can be charged to the delay. */
    if (t5_pend_seen) {
        uint32_t lag = fm1_ticks() - t5_pend_t0;
        t5_pend_seen = 0;
        if (lag > isr_entry_lag)
            isr_entry_lag = lag;
    }
    p = fm1_audio_pending();
    fm1_audio_ack_aux(p);
    if (p & FM1_AUDIO_HALF) {
        uint32_t half = fm1_audio_free_half();
        int32_t *o = &abuf[half * HALF_WORDS];
        int32_t m = master_q12;                 /* once a block, not once a word: the
                                                 * knob cannot change mid-buffer and
                                                 * zip the two halves of one block */
        uint32_t i, b;
        WHERE_I(WI_CLEAR);
        for (i = 0; i < HALF_WORDS; i++)
            rbuf[i] = 0;
        uac_render_start();
        WHERE_I(WI_RENDER);
        app_audio(rbuf, HALF_FRAMES);
        WHERE_I(WI_MASTER);
        /* ONE PASS: master, clip, the computer's copy, and the shift to
         * 24-bit left-justified -- in that order, per word, so no word in
         * abuf is ever seen part-way through it. (The old code was three
         * sweeps and the shift was last; see the buffer's comment above.)
         *
         * WHAT uac_tap NEEDS, and why the Q15 goes back into rbuf. It takes
         * Q15 and clamps with uac_s16 to +-32768; handed the shifted words it
         * would clamp every one of them to full scale, so it cannot read
         * abuf. It must also see the value AFTER the master scale and the
         * clip -- "the computer records what the speaker plays" -- so it
         * cannot read what the engine left either. The scaled, clipped Q15 is
         * therefore written back over rbuf, which the engine is finished with
         * by now and which nothing else reads.
         *
         * STILL IN 32-FRAME CHUNKS. uac_tap publishes ua_w at the end of each
         * call, so chunking is what lets a uac_service nested in this render
         * see the block arrive in eight steps instead of all at once at the
         * end; it is also the granularity of uac_tap's own overrun check. One
         * call for the whole block would change both. */
        for (b = 0; b < HALF_FRAMES; b += 32u) {
            int32_t *s = rbuf + 2u * b, *d = o + 2u * b;
            uint32_t j;
            for (j = 0; j < 64u; j++) {
                int32_t v = (s[j] * m) >> 12;
                v = v > 32767 ? 32767 : v < -32767 ? -32767 : v;
                s[j] = v;
                d[j] = v << 7;
            }
            uac_tap(s, 32u);                    /* the computer records what the speaker plays */
        }
        /* DID THE DMA OVERTAKE US? The half it is free to read was latched
         * before the fill; if it has moved, it reached this buffer while we
         * were still writing it and some of what went out was not this
         * block. This is the dropout counter -- the one number that says
         * whether any of the rest of this worked. */
        if (fm1_audio_free_half() != half)
            late_blocks++;
        fm1_audio_ack_half();
    }
    WHERE_I(WI_NONE);
    in_audio = 0;
}
extern void isr_alnk0(void);

/* The ISR counters' half of telemetry_clear. It lives here rather than in
 * drone.c's telemetry_clear because everything it zeroes is written by an
 * interrupt handler in this file, and a counter cleared a long way from
 * where it is set is a counter that gets forgotten when one of the two
 * moves. bridge.c calls both, side by side, so one window is one window.
 *
 * uac.missed comes too: it is the only counter that says whether the USB
 * audio endpoint went unfed, which is the one thing a change to the 10 kHz
 * timer's priority could break without touching the speaker at all. */
static void platform_tele_clear(void)
{
    late_blocks = 0;
    isr_entry_lag = 0;
    t5_peak = 0;
    t5_in_audio = 0;
    t5_gap_peak = 0;
    t5_gap_big = 0;
    t5_gap_last = 0;
    t5_gap_where = 0;
    t5_gap_wisr = 0;
    t5_gap_ms = 0;
    fm1_c1_wait_max = 0;
    fm1_lcd_timeouts = 0;
    fm1_p33_timeouts = 0;
    st_saves = 0;
    st_erase_us = 0;
    st_prog_us = 0;
    st_save_ticks = 0;
    uac.missed = 0;
}

/* ---- the main loop's duties: watchdog, USB, the installer's update request, the MASTER knob */
static void platform_poll(void)
{
    static int32_t knob_avg = 512 * 16;
    int32_t a;
    WHERE(W_POLL_WDT);
    fm1_wdt_feed();
    WHERE(W_POLL_USB);
    usb_retry(fm1_ms);
    WHERE(W_POLL_BRIDGE);
    bridge_poll();
    WHERE(W_POLL_OTA);
    ota_service();
    WHERE(W_POLL_ADC);
    if (usb.ota_req) {
        usb.ota_req = 0;
        if (flash_ok)
            ota_session();                      /* returns only if nothing was committed */
    }
    if (usb.uboot_req) {
        fm1_audio_stop();
        lcd_fill(0, 0, 240, 240, C_BLACK);
        draw_text_box(0, 110, 240, &FONT_S, "UBOOT (USB)", C_WHITE, 1);
        usb_detach();
        fm1_delay_ms(30);
        bootguard.pending = 0;
        fm1_enter_uboot();
    }
    if (fm1_ms >= 30000u && bootguard.pending)
        bootguard_clear(&bootguard);            /* 30 s up: this firmware boots */
    if ((a = fm1_adc_read(FM1_ADC_MASTER)) >= 0) {
        uint32_t k10;
        knob_avg += (a * 16 - knob_avg) / 8;
        k10 = (uint32_t)(knob_avg / 16);
        master_q12 = (int32_t)((k10 * k10) >> 8);
    }
    WHERE(W_MAIN_TOP);
}

static void fm1_fault(const fm1_crash_t *c)
{
    char b[12];
    uint32_t i, t0, v[3] = {c->vec, c->pc, c->rets};
    fm1_audio_stop();
    lcd_fill(0, 0, 240, 240, RGB(160, 0, 0));
    draw_text_box(0, 20, 240, &FONT_S, APP_NAME " CRASH", C_WHITE, 1);
    for (i = 0; i < 3u; i++) {
        uint32_t k;
        for (k = 0; k < 8u; k++) b[k] = "0123456789ABCDEF"[(v[i] >> (28u - 4u * k)) & 15u];
        b[8] = 0;
        draw_text_box(10, 60 + i * 20, 220, &FONT_S, b, C_WHITE, 0);
    }
    t0 = fm1_ticks();
    while ((uint32_t)(fm1_ticks() - t0) < 8000u * 1000u * FM1_TICKS_PER_US)
        fm1_wdt_feed();
    fm1_reboot();
}

/* --- the engine's worker seam, bound to the second core -------------------
 *
 * dsp/ is MIT and may not include hal/fm1_cpu1.h, which is GPL-3.0. It calls
 * through three function pointers instead (dsp/shared/fm1_par.h) and this is
 * where the two meet: GPL on this side, MIT on the other, nothing derived
 * across the line.
 *
 * Thin on purpose. Every decision that matters -- the 20 ms start timeout,
 * the 4 ms job timeout, the check word for units whose core 1 answers wrong,
 * holding it for good after one bad answer -- already lives in the HAL. */
static int par_on(void)   { return fm1_cpu1_state() == 1u; }
static int par_run(void (*fn)(uint32_t), uint32_t arg)
{
    int rc;
    uint32_t w = fm1_where_i;
    WHERE_I(WI_C1RUN);
    rc = fm1_cpu1_run(fn, arg);
    WHERE_I(w);
    return rc;
}
/* The crumb matters most HERE. fm1_cpu1_wait spins for up to 4 ms by
 * design, and it is the only place in a render where this core stops on
 * something it does not control. */
static int par_wait(void)
{
    int rc;
    uint32_t w = fm1_where_i;
    WHERE_I(WI_C1WAIT);
    rc = fm1_cpu1_wait();
    WHERE_I(w);
    return rc;
}

static const fm1_par_ops_t fm1_par_cpu1 = { par_on, par_run, par_wait };

/* FX HELD AT POWER-ON: STAY ON ONE CORE. The escape hatch, not the switch.
 *
 * It was the other way round for one build -- the second core only came up
 * if FX was held -- and that was wrong twice over. The split is the feature,
 * so it belongs on by default; and the window below starts the moment this
 * is called, before the screen is up, so anyone pressing FX when they see
 * something has already missed it. A control that is easy to miss is a poor
 * way to enable a feature and a fine way to escape one.
 *
 * What it escapes: a unit where the split turns out to be slower, or any
 * doubt about the second core at all. bootguard covers a boot that HANGS;
 * this covers one that merely disappoints.
 *
 * A held key and not a stored setting, deliberately. A stored one would have
 * to live in the patch -- the global parameter table is full at 255 -- and a
 * machine-wide switch does not belong in a patch.
 *
 * Held THROUGHOUT a window rather than glimpsed, as recovery_key does, after
 * a settle, because a key bouncing at power-on must not decide this. */
static int cpu1_off_key(void)
{
    uint32_t start, agree = 0;

    start = fm1_ticks();
    while ((uint32_t)(fm1_ticks() - start) < 40u * 1000u * FM1_TICKS_PER_US) {
        fm1_wdt_feed();
        fm1_input_scan();                    /* settle: scanned, not read */
    }

    start = fm1_ticks();
    while ((uint32_t)(fm1_ticks() - start) < 150u * 1000u * FM1_TICKS_PER_US) {
        fm1_wdt_feed();
        fm1_input_scan();
        if (fm1_in.buttons & (1u << BTN_FX)) {
            if (++agree >= 8u) return 1;
        } else {
            agree = 0;
        }
    }
    return 0;
}

/* WHICH UNIT THIS IS, kept where the bridge can reach it.
 *
 * The UID is read once at boot, for the USB serial, and was then thrown away
 * -- it lived in a stack buffer inside fm1_cstart and nothing else ever saw
 * it. Two FM-1s on one bench need more than that: a host that has verified
 * both units are MD-Ones still has to tell them apart, and the identity
 * string cannot do it because it is baked into the firmware IMAGE, so two
 * units flashed from one build report the same thing. This names the BOX.
 *
 * REMEMBERED AT BOOT, NEVER RE-READ. fl_uid_ram holds the SPI bus and the
 * flash is not readable while it runs, so calling it from the bridge -- in
 * the middle of a running synthesiser, with audio streaming from XIP --
 * would be a fault looking for somewhere to happen. Sixteen bytes of BSS is
 * the cheaper answer by a wide margin.
 *
 * A PART THAT DOES NOT IMPLEMENT 0x4B ANSWERS ALL 0xFF OR ALL 0x00 and
 * reports no error, so this makes the same all-bytes-equal check usb.c makes
 * before deriving a serial, and for the same reason: an ID shared by every
 * unit is worse than no ID, because a host would fold two units together
 * while believing it had told them apart. Not usable means fm1_uid_ok stays
 * 0 and the bridge sends zeros, which the host reads as "no UID" and falls
 * back to exactly the behaviour it had before this existed. */
static uint8_t fm1_uid[16];
static uint8_t fm1_uid_ok;

static void fm1_uid_remember(const uint8_t *uid)
{
    uint32_t i;
    for (i = 1u; i < 16u && uid[i] == uid[0]; i++) ;
    if (i == 16u)
        return;                              /* every byte the same: not an identity */
    for (i = 0; i < 16u; i++)
        fm1_uid[i] = uid[i];
    fm1_uid_ok = 1u;
}

void fm1_cstart(void)
{
    extern uint32_t _data_start[], _data_end[], _data_load[], _bss_start[], _bss_end[];
    extern uint32_t _pool_start[], _pool_end[], _rt_start[], _rt_end[], _rt_load[];
    extern uint32_t _ft_start[], _ft_end[], _ft_load[];
    extern uint32_t _c1_start[], _c1_end[], _c1_load[];
    uint32_t *s, *d, p3, boot_mode;
    /* HOLD THE SECOND CORE FIRST, before anything else and before the RAM
     * below is cleared.
     *
     * Not because we started it -- this runs on the very first boot too --
     * but because a reset that did not hold it leaves it running in RAM we
     * are about to zero, executing whatever lands there. A watchdog reset,
     * a fault, or another firmware entirely can arrive here with core 1
     * live. Registers only, so it is safe when it has never run. */
    fm1_cpu1_halt();
    fm1_time_init();
    /* AND HAND THE TIMER TO THE ENGINE, the moment it is running.
     *
     * The engine stamps every note event it is given and turns the stamp
     * into a sample offset inside the block (dsp/shared/fm1_clock.h), which
     * is what makes a note land where it was played rather than at the next
     * block boundary. Bound HERE and not in app_main, so that anything
     * enqueued during boot -- the patch load's notes and gates -- is
     * stamped by the same clock as a key press. Unbound the engine simply
     * applies everything at the block boundary, as it always did. */
    fm1_clock_bind(fm1_ticks);
    fm1_reset_reason();
    p3 = fm1_boot.p3_rst;
    fm1_wdt_arm(0x0D);
    if ((p3 & 1u) && !(p3 & (4u | 0x40u)))
        bootguard_clear(&bootguard);
    boot_mode = bootguard_begin(&bootguard);
    if (boot_mode == BOOT_ROM)
        fm1_enter_uboot();
    fm1_irq_init();
    for (d = _bss_start; d < _bss_end; d++) *d = 0;
    for (d = _pool_start; d < _pool_end; d++) *d = 0;
    for (s = _data_load, d = _data_start; d < _data_end; s++, d++) *d = *s;
    for (s = _rt_load, d = _rt_start; d < _rt_end; s++, d++) *d = *s;
    /* The audio path, copied out of flash ONCE. Static placement, not an
     * overlay: nothing is paged back in later, so there is no run-time
     * flash access to pay for. It must land before fm1_guard_enable below,
     * which is what then allows the PC to enter it. */
    for (s = _ft_load, d = _ft_start; d < _ft_end; s++, d++) *d = *s;
    /* The second core's waiting loop, for the same reason as the flash
     * driver: an idle core 1 must never fetch from the flash. */
    for (s = _c1_load, d = _c1_start; d < _c1_end; s++, d++) *d = *s;
    fm1_mailbox_clear();
    fm1_guard_enable(FM1_GUARD_STACK | FM1_GUARD_WRITE | FM1_GUARD_BUS | FM1_GUARD_PC);
    fm1_boot.p3_rst = (uint8_t)p3;
    if (boot_mode == BOOT_RECOVERY || recovery_key())
        recovery_main();                        /* OCT- at power-on: the USB rescue */
    flash_ok = FL_FAR(fl_jedec_ram)() == 0x856014u;
    /* The USB serial number, before usb_start: which UNIT this is, so two
     * FM-1s can share a computer (src/usb.c usb_serial_set). The buffer is
     * on the stack because the RAM driver cannot read a flash pointer while
     * it holds the bus. */
    if (flash_ok) {
        uint8_t uid[16];
        if (!FL_FAR(fl_uid_ram)(uid)) { fm1_uid_remember(uid); usb_serial_set(uid); }
    }
    ota_boot_cleanup();
    lcd_init();
    lcd_fill(0, 0, 240, 240, C_BLACK);
    fm1_input_init();
    fm1_adc_init();

    /* THE SECOND CORE, AND WHY IT IS OFF BY DEFAULT.
     *
     * AN IDLE CORE 1 IS NOT FREE. It sits in a spin loop reading the
     * mailbox with a csync every iteration, at full clock, and THE CORES
     * SHARE THE CACHES (hal/fm1_cpu1.h). Started with nothing to do it
     * buys nothing and costs contention: the device went from 96% to 99%
     * on the heaviest patch, into audible artefacts, the moment it was
     * brought up at boot. Felucca defaults its own 2ND CORE to off for
     * what is probably this reason.
     *
     * That cost 3 points when it was started with nothing to do -- 96% to
     * 99% on the heaviest patch, into audible artefacts. It is only worth
     * running because the render is now SPLIT across it (fm1_par.h,
     * Drone::RenderVoiceRange), which should be worth far more than the 3.
     *
     * HOLD FX AT POWER-ON TO STAY ON ONE CORE, if it ever is not.
     *
     * Starting at all must happen HERE: at power-on, before the audio and
     * the timers, because started later it never reaches its entry
     * (Felucca). It boots through the chip's ROM, which the PC limits
     * refuse, so they are open across the call and re-armed the moment it
     * has reported in -- and before fm1_guard_lock_top() below, since its
     * entry word at 0x01C7FFF8 is inside the region that write-protects.
     *
     * SKIPPED AFTER A FAILED BOOT: bootguard.failed counts boots that did
     * not complete, so if bringing core 1 up is what hangs us, the next
     * boot does not try. */
    if (!bootguard.failed && !cpu1_off_key()) {
        fm1_guard_pc_open();
        fm1_cpu1_start();
        fm1_guard_enable(FM1_GUARD_PC);
        /* Bind the HAL to the engine's seam, and only if the core actually
         * answered. An engine handed a worker that is not there would wait
         * out the timeout on every block -- slower than never splitting. */
        if (fm1_cpu1_state() == 1u)
            fm1_par_bind(&fm1_par_cpu1);
    }

    fm1_audio_init(abuf, HALF_WORDS, isr_alnk0, 3);   /* (abuf is zero: .bss) */
    usb_start();
    fm1_timer5_start(isr_timer5, 4);
    fm1_guard_lock_top();
    fm1_irq_enable_all();
    app_main();
    for (;;)
        platform_poll();
}
#endif
