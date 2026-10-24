/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the MD-One authors */
/* FM-BRIDGE: the PC side of MD-One, over MIDI SysEx.
 *
 * Patch read and restore first, because everything else is built on it: a
 * librarian, a VST that can snapshot and recall, a performance rig that can
 * reload a whole instrument between songs. What this file moves is the
 * EXACT image drone.c saves to flash -- the same patch_t, through the same
 * patch_store and patch_apply -- so a patch that round-trips here is a patch
 * the instrument itself could have written. A parallel serialiser that
 * agreed with the real one today and drifted next month is the one failure
 * this design refuses to allow.
 *
 * THE FRAME:
 *
 *   F0 7D 4D 31 <cmd> pack7(<body>) F7
 *
 * 0x7D is the manufacturer ID MIDI reserves for non-commercial and
 * educational use, which is exactly what this is -- so the bridge cannot
 * collide with a real vendor's dialect no matter whose DAW it is plugged
 * into. 4D 31 is "M1", which separates us from everyone else using 0x7D.
 * The body is 8-to-7 packed (ota_pack7) so it can carry arbitrary bytes.
 *
 * THE COMMANDS. Host to device is 0x0n, device to host is 0x4n:
 *
 *   01 HELLO                      -> 41 INFO    proto, magic, voices, sizes
 *   02 DUMP                       -> 42 DATA x N, then 43 END with a CRC
 *   03 LOAD_BEGIN  size16         -> 44 ACK
 *   04 LOAD_DATA   seq, n, bytes  -> 44 ACK
 *   05 LOAD_END    crc16          -> 44 ACK     applied, or a reason not to
 *
 * NOTHING IS APPLIED UNTIL THE CRC MATCHES. A patch arrives over several
 * frames and MIDI has no delivery guarantee worth the name -- a USB hub
 * glitch mid-transfer would otherwise leave the instrument holding half of
 * one patch and half of another, which is both silent and unexplainable.
 * The staging buffer is filled, checked whole, and only then handed to
 * patch_apply.
 *
 * It runs in the main loop, never the audio ISR: ota_wire_send blocks while
 * the USB queue drains, and the one thing this must not do is miss a block.
 */

#define BR_ID0      0x7Du           /* non-commercial manufacturer ID */
#define BR_ID1      0x4Du           /* 'M' */
#define BR_ID2      0x31u           /* '1' */
#define BR_HDR      4u              /* 7D 4D 31 cmd */
#define BR_PROTO    1u

#define BR_C_HELLO      0x01u
#define BR_C_DUMP       0x02u
#define BR_C_LOAD_BEGIN 0x03u
#define BR_C_LOAD_DATA  0x04u
#define BR_C_LOAD_END   0x05u

#define BR_R_INFO       0x41u
#define BR_R_DATA       0x42u
#define BR_R_END        0x43u
#define BR_R_ACK        0x44u

/* ACK codes. Everything that can go wrong says WHICH thing went wrong --
 * a bridge that only answers "no" is a bridge nobody can debug from the
 * other end of a USB cable. */
#define BR_OK        0u
#define BR_E_SEQ     1u             /* chunks arrived out of order */
#define BR_E_ROOM    2u             /* more bytes than the patch holds */
#define BR_E_CRC     3u             /* the whole image did not check */
#define BR_E_SIZE    4u             /* the host's idea of patch_t is not ours */
#define BR_E_STATE   5u             /* data or end without a begin */

/* 112 raw bytes a chunk: 128 on the wire after packing, which keeps a frame
 * comfortably inside the 640-byte collector and well under the point where a
 * USB-MIDI stall would matter. */
#define BR_CHUNK    112u

static uint8_t  br_body[BR_CHUNK + 8u];
static uint8_t  br_wire[BR_HDR + 2u + ((BR_CHUNK + 8u) * 8u + 6u) / 7u];
static patch_t  br_stage;
static uint32_t br_got;             /* bytes staged so far */
static uint8_t  br_seq;             /* the chunk we expect next */
static uint8_t  br_loading;

static int br_send(uint8_t cmd, const uint8_t *body, uint32_t n)
{
    uint32_t w = 0;
    br_wire[w++] = 0xF0u;
    br_wire[w++] = BR_ID0;
    br_wire[w++] = BR_ID1;
    br_wire[w++] = BR_ID2;
    br_wire[w++] = cmd;
    w += ota_pack7(body, n, br_wire + w);
    br_wire[w++] = 0xF7u;
    return ota_wire_send(br_wire, w);
}

static void br_ack(uint8_t code)
{
    br_body[0] = code;
    br_send(BR_R_ACK, br_body, 1u);
}

/* Who we are, and the shapes the host must agree with before it sends
 * anything. The host checks these rather than trusting a mirrored header:
 * a constant copied into a Python file is a constant that goes stale, and
 * the failure would be a patch written into the wrong parameters. */
static void br_hello(void)
{
    uint32_t n = sizeof(patch_t);
    br_body[0] = BR_PROTO;
    br_body[1] = PATCH_MAGIC;
    br_body[2] = (uint8_t)NV;
    br_body[3] = (uint8_t)FD_NPARAM;
    br_body[4] = (uint8_t)(FD_NGPARAM & 0xFFu);
    br_body[5] = (uint8_t)(FD_NGPARAM >> 8);
    br_body[6] = (uint8_t)(n & 0xFFu);
    br_body[7] = (uint8_t)(n >> 8);
    br_send(BR_R_INFO, br_body, 8u);
}

static void br_dump(void)
{
    const uint8_t *p = (const uint8_t *)&br_stage;
    uint32_t n = sizeof(patch_t), off = 0, seq = 0;
    uint32_t total = (n + BR_CHUNK - 1u) / BR_CHUNK;

    /* Taken fresh, not from the last save: the point of a dump is what the
     * instrument sounds like NOW, including every knob moved since. */
    patch_store(&br_stage);

    while (off < n) {
        uint32_t k = n - off < BR_CHUNK ? n - off : BR_CHUNK, i;
        br_body[0] = (uint8_t)seq;
        br_body[1] = (uint8_t)total;
        br_body[2] = (uint8_t)k;
        for (i = 0; i < k; i++)
            br_body[3 + i] = p[off + i];
        if (br_send(BR_R_DATA, br_body, 3u + k) < 0)
            return;                 /* the host went away mid-dump */
        off += k;
        seq++;
    }
    {
        uint32_t c = ota_crc16(p, n, 0);
        br_body[0] = (uint8_t)(c & 0xFFu);
        br_body[1] = (uint8_t)(c >> 8);
        br_send(BR_R_END, br_body, 2u);
    }
}

static void br_load_begin(const uint8_t *b, uint32_t n)
{
    uint32_t want;
    if (n < 2u) { br_ack(BR_E_SIZE); return; }
    want = (uint32_t)b[0] | ((uint32_t)b[1] << 8);
    /* The host says how big its patch is before sending a byte of it. A
     * mismatch here is a host built against a different firmware, and the
     * only safe answer is to refuse -- the bytes would land in the wrong
     * parameters and sound like a patch, which is the worst way to fail. */
    if (want != sizeof(patch_t)) { br_ack(BR_E_SIZE); return; }
    br_got = 0;
    br_seq = 0;
    br_loading = 1;
    br_ack(BR_OK);
}

static void br_load_data(const uint8_t *b, uint32_t n)
{
    uint8_t *dst = (uint8_t *)&br_stage;
    uint32_t k, i;

    if (!br_loading)            { br_ack(BR_E_STATE); return; }
    if (n < 2u)                 { br_ack(BR_E_SIZE);  return; }
    if (b[0] != br_seq)         { br_ack(BR_E_SEQ);   return; }
    k = b[1];
    if (n < 2u + k)             { br_ack(BR_E_SIZE);  return; }
    if (br_got + k > sizeof(patch_t)) { br_ack(BR_E_ROOM); return; }

    for (i = 0; i < k; i++)
        dst[br_got + i] = b[2 + i];
    br_got += k;
    br_seq++;
    br_ack(BR_OK);
}

static void br_load_end(const uint8_t *b, uint32_t n)
{
    uint32_t want, got;

    if (!br_loading)  { br_ack(BR_E_STATE); return; }
    if (n < 2u)       { br_ack(BR_E_SIZE);  return; }
    br_loading = 0;
    if (br_got != sizeof(patch_t)) { br_ack(BR_E_SIZE); return; }

    want = (uint32_t)b[0] | ((uint32_t)b[1] << 8);
    got  = ota_crc16((const uint8_t *)&br_stage, sizeof(patch_t), 0);
    if (want != got) { br_ack(BR_E_CRC); return; }

    /* The magic is checked for the same reason the boot path checks it: a
     * patch from another firmware version has its bytes in other places. */
    if (br_stage.magic != PATCH_MAGIC) { br_ack(BR_E_SIZE); return; }

    patch_apply(&br_stage);
    redraw_req = 1;
    br_ack(BR_OK);
}

/* One received frame, if it is ours. Called from platform_poll, just ahead
 * of ota_service.
 *
 * IT CONSUMES ONLY FRAMES ADDRESSED TO THE BRIDGE, and that is what keeps
 * the installer working. ota_frame_get is a peek -- ota_frame_done is what
 * releases the frame -- so returning without calling done leaves the frame
 * exactly where it was for ota_service to take. The M-UPGRADE dialect
 * begins 00 59 after unpacking and never carries our 7D 4D 31, so the two
 * protocols cannot take each other's mail even though they share one
 * collector and one main loop.
 *
 * The same property makes this safe to reach during an OTA session, which
 * polls through here while it waits.
 */
static void bridge_service(void)
{
    const uint8_t *f;
    uint32_t n, bn;
    uint8_t cmd;

    if (!ota_frame_get(&f, &n))
        return;
    if (n < BR_HDR || f[0] != BR_ID0 || f[1] != BR_ID1 || f[2] != BR_ID2)
        return;                     /* not ours: leave it for the updater */

    cmd = f[3];
    bn = ota_unpack7(f + BR_HDR, n - BR_HDR, br_body, sizeof br_body);
    if (bn > sizeof br_body)
        bn = sizeof br_body;        /* longer than any command we have */

    /* Released BEFORE the reply, and only after everything needed has been
     * copied out of it -- `f` points into the collector, which re-arms the
     * moment this returns. br_send blocks while the USB queue drains, and
     * holding the collector shut for that long drops whatever the host sends
     * next, which for a host streaming a patch is the next chunk. */
    ota_frame_done();

    switch (cmd) {
    case BR_C_HELLO:      br_hello();                 break;
    case BR_C_DUMP:       br_dump();                  break;
    case BR_C_LOAD_BEGIN: br_load_begin(br_body, bn); break;
    case BR_C_LOAD_DATA:  br_load_data(br_body, bn);  break;
    case BR_C_LOAD_END:   br_load_end(br_body, bn);   break;
    default: break;                 /* a command from a newer host: ignored */
    }
}
