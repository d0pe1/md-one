/* SPDX-License-Identifier: GPL-3.0-only */
/* Application-level recovery, not a second firmware bank. The intact app's
 * startup, RAM flash driver and USB stack are still required. TIMER5, audio,
 * settings, samples, projects, editor and normal UI are never started here. */
static uint32_t recovery_last, recovery_fraction, recovery_usb_last;

static void recovery_poll(void)
{
    uint32_t now = fm1_ticks(), elapsed = now - recovery_last;
    recovery_last = now;
    /* Split before adding: also safe across the 32-bit TIMER4 wrap. */
    fm1_ms += elapsed / (1000u * FM1_TICKS_PER_US);
    recovery_fraction += elapsed % (1000u * FM1_TICKS_PER_US);
    fm1_ms += recovery_fraction / (1000u * FM1_TICKS_PER_US);
    recovery_fraction %= 1000u * FM1_TICKS_PER_US;
    fm1_wdt_feed();
    if (now - recovery_usb_last >= 500u * FM1_TICKS_PER_US) {
        recovery_usb_last = now;
        usb_poll();
    }
}

static void recovery_step(void)
{
    recovery_poll();
    usb_retry(fm1_ms);
    if (usb.uboot_req) {
        usb_detach();
        fm1_delay_ms(30);
        bootguard_clear(&bootguard);
        fm1_enter_uboot();
        return;
    }
    ota_service();
    if (usb.ota_req) {
        usb.ota_req = 0;
        if (flash_ok) ota_session();         /* same validated updater as normal mode */
    }
}

/* Is OCT- held at power-on?
 *
 * This failed on real hardware three cold boots in a row while passing in
 * the emulator every time -- which is exactly why it was wrong. The first
 * version scanned for 50 ms and then trusted a SINGLE reading:
 *
 *     return bootguard_manual(fm1_in.buttons);
 *
 * At that point in boot the shift register driving the key matrix still
 * holds whatever it powered up with and the row lines have not settled. The
 * test wants OCT- held and OCT+ NOT held -- `(buttons & 3) == 1` -- so one
 * phantom closure on OCT+ reads 3 instead of 1 and the rescue silently does
 * not fire. The emulator returns clean settled state on the first frame, so
 * it passes there always and can never show this.
 *
 * So: discard the first 50 ms outright, then require the answer to agree
 * with itself across consecutive frames before believing it. A phantom
 * closure lasts a frame or two; a finger lasts thousands.
 */
#define RECOVERY_SETTLE_MS  50u     /* discarded: the matrix is still waking */
#define RECOVERY_WATCH_MS  150u     /* sampled after that */
#define RECOVERY_AGREE       8u     /* consecutive frames that must concur */

static int recovery_key(void)
{
    uint32_t start, agree = 0;

    fm1_input_init();

    start = fm1_ticks();
    while ((uint32_t)(fm1_ticks() - start)
           < RECOVERY_SETTLE_MS * 1000u * FM1_TICKS_PER_US) {
        fm1_wdt_feed();
        fm1_input_scan();           /* scanned, deliberately not read */
    }

    start = fm1_ticks();
    while ((uint32_t)(fm1_ticks() - start)
           < RECOVERY_WATCH_MS * 1000u * FM1_TICKS_PER_US) {
        fm1_wdt_feed();
        fm1_input_scan();
        if (bootguard_manual(fm1_in.buttons)) {
            if (++agree >= RECOVERY_AGREE) return 1;
        } else {
            agree = 0;              /* held THROUGHOUT, not merely glimpsed */
        }
    }
    return 0;
}

static void recovery_main(void)
{
    recovery_active = 1;
    bootguard.pending = 2;                   /* WDT/exception here falls back to ROM */
    recovery_last = recovery_usb_last = fm1_ticks();
    recovery_fraction = fm1_ms = 0;
    /* No persist_boot or OTA cleanup: no flash write just for entering rescue. */
    flash_ok = FL_FAR(fl_jedec_ram)() == 0x856014u;
    /* The USB serial number, before usb_start: which UNIT this is, so two
     * FM-1s can share a computer (src/usb.c usb_serial_set). The buffer is
     * on the stack because the RAM driver cannot read a flash pointer while
     * it holds the bus. */
    if (flash_ok) {
        uint8_t uid[16];
        if (!FL_FAR(fl_uid_ram)(uid)) usb_serial_set(uid);
    }
    lcd_init();
    lcd_fill(0, 0, 240, 240, C_BLACK);
    draw_text_box(0, 64, 240, &FONT_S, APP_NAME " USB RESCUE", C_WHITE, 1);
    draw_text_box(0, 96, 240, &FONT_S, "CONNECT USB", C_WHITE, 1);
    draw_text_box(0, 124, 240, &FONT_S,
                  flash_ok ? "OPEN THE INSTALLER" : "UNKNOWN FLASH", C_WHITE, 1);
    draw_text_box(0, 164, 240, &FONT_S, "AUDIO OFF", C_WHITE, 1);
    lcd_sync();
    usb_start();
    for (;;) recovery_step();
}
