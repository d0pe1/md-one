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
 *   06 SUBSCRIBE   on             -> 44 ACK,    then 45 CHANGE as things move
 *   07 TELEMETRY   flags          -> 46 TELE    the instrument's own counters
 *   0A DESCRIBE    [blk [inst]]   -> 47 DESC x N, then 43 END with a CRC
 *   0B PARAM_GET   blk, inst, ctl -> 48 PARAM   one value
 *   0C PARAM_SET   blk, inst, ctl, v -> 48 PARAM  the value AFTER clamping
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

/* The parameter address. MIT, shared with dsp/tests/test_blocks.cc, which is
 * where the triple is proved to be a bijection onto all 494 parameters. */
#include "fm1_blocks.h"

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
#define BR_C_SUBSCRIBE  0x06u
#define BR_C_TELEMETRY  0x07u
/* The FX pipeline: body[0] is 0 or 1. The same switch SHIFT + ALGORITHM
 * throws on GLO/BENCH, reachable from a host so that the two arrangements
 * can be measured one after the other without anybody standing at the
 * instrument turning a knob between the readings -- which is exactly the
 * kind of hand gesture that lands in a max-hold peak. */
#define BR_C_PIPE       0x08u
/* WRITE THE PATCH NOW, the same thing SHIFT + SAVE does.
 *
 * Here for a measurement reason and not for convenience. The save is the one
 * expensive thing the instrument does that a host could not previously
 * provoke -- it is reached only from the panel, or from an idle timer that
 * waits for silence -- and it is also the only path that holds the
 * interrupts off for milliseconds at a stretch. "Does a save stop the tick,
 * and for how long" was therefore a question that needed somebody standing
 * at the instrument pressing buttons, which is the one condition under which
 * the answer cannot be read cleanly.
 *
 * It writes what the instrument is holding right now, through the same
 * patch_store the panel uses, so it cannot save something the player did not
 * have. */
#define BR_C_SAVE       0x09u

/* --- THE PARAMETER ADDRESS (block, instance, control) ---------------------
 *
 * Added because a VST3 is about to be built against this instrument, and a
 * VST3 parameter ID MUST be stable across plugin versions: if it moves,
 * every saved project's automation silently re-points at a different knob.
 *
 * The flat index cannot be that ID. It is a derived value -- `base +
 * instance * stride + control` -- and docs/dsp/HOST_CONTROL.md section 4
 * records `G_FX_STRIDE` going 12 -> 14 -> 17 -> 25 in this project's own
 * history, each time renumbering the LFOs, the envelopes, the mix buses and
 * the whole modulation matrix. Every one of those breaks is INVISIBLE to a
 * (block, instance, control) host: (FX, 0, P1) meant the same control before
 * and after all three.
 *
 * The CC paging on channels 5-7 made all 494 parameters REACHABLE. It did
 * not make them STABLE -- a page address is `idx / 118` and `idx % 118` off
 * the same flat index. This is the half that was still open.
 *
 * The block ids and the triple -> index resolution are dsp/engine/
 * fm1_blocks.h, which is MIT and shared with the host-side test. Its
 * compile-time assertions are the part that matters: the blocks must TILE
 * their tables, so a parameter appended without an address, or a stride
 * moved without the block table moving with it, stops the build.
 *
 * NOTHING STORED CHANGES. PATCH_MAGIC is untouched: this is an addressing
 * scheme over the same bytes, not a new format. Appended command numbers,
 * appended reply numbers, appended INFO bytes -- an older host sees exactly
 * what it saw before. */
#define BR_C_DESCRIBE   0x0Au
#define BR_C_PARAM_GET  0x0Bu
#define BR_C_PARAM_SET  0x0Cu

#define BR_R_INFO       0x41u
#define BR_R_DATA       0x42u
#define BR_R_END        0x43u
#define BR_R_ACK        0x44u
#define BR_R_CHANGE     0x45u
#define BR_R_TELE       0x46u
#define BR_R_DESC       0x47u
#define BR_R_PARAM      0x48u

/* What this instrument can do beyond the original six commands, reported as
 * the ninth byte of INFO. A host that reads eight bytes and stops is a host
 * that sees proto 1 and the original surface, which is correct for it. */
#define BR_FEAT_PARAM   0x01u       /* DESCRIBE, PARAM_GET, PARAM_SET */
#define BR_FEAT         BR_FEAT_PARAM

/* ACK codes. Everything that can go wrong says WHICH thing went wrong --
 * a bridge that only answers "no" is a bridge nobody can debug from the
 * other end of a USB cable. */
#define BR_OK        0u
#define BR_E_SEQ     1u             /* chunks arrived out of order */
#define BR_E_ROOM    2u             /* more bytes than the patch holds */
#define BR_E_CRC     3u             /* the whole image did not check */
#define BR_E_SIZE    4u             /* the host's idea of patch_t is not ours */
#define BR_E_STATE   5u             /* data or end without a begin */
#define BR_E_ADDR    6u             /* the triple names no parameter */

/* 112 raw bytes a chunk: 128 on the wire after packing, which keeps a frame
 * comfortably inside the 640-byte collector and well under the point where a
 * USB-MIDI stall would matter. */
#define BR_CHUNK    112u

/* How often the instrument is compared against what the host last saw, and
 * the most delta bytes one frame carries.
 *
 * 25 ms is a knob's worth of resolution without flooding the port: a sweep
 * that takes a second arrives as forty updates, which is finer than anyone
 * can turn and far below what a DAW notices. Polling faster would send the
 * same gesture in more frames and tell the host nothing it did not have. */
#define BR_SCAN_MS   25u
/* How long an unfinished LOAD may hold the subscription down. A host sends
 * the whole patch in a few milliseconds; two seconds of silence is a host
 * that is not coming back. Long enough that no healthy transfer can trip it,
 * short enough that a player does not sit wondering why the editor stopped
 * following the panel. */
#define BR_LOAD_MS 2000u
#define BR_DELTA_MAX 96u

/* The staging buffer is shared by every reply, and the longest one is no
 * longer a dump chunk: TELEMETRY is 138 bytes at rev 5 and grows by a few
 * every time a counter is appended. Sized from the larger of the two, with
 * room to append again, so the next rev is one number and not a silent
 * overrun of a buffer named after the OTHER user of it.
 *
 * A DESC frame is 2 + BR_CHUNK = 114 bytes, so the dump-chunk assert below
 * covers it as well. TELEMETRY at 158 is still the longest thing in here and
 * is what the 192 is sized from; nothing added for the parameter address
 * moved that. */
#define BR_BODY_MAX 192u
typedef char br_body_holds_a_dump_chunk[BR_BODY_MAX >= BR_CHUNK + 8u ? 1 : -1];

static uint8_t  br_body[BR_BODY_MAX];
static uint8_t  br_wire[BR_HDR + 2u + (BR_BODY_MAX * 8u + 6u) / 7u];
static patch_t  br_stage;
static uint32_t br_got;             /* bytes staged so far */
static uint8_t  br_seq;             /* the chunk we expect next */
static uint8_t  br_loading;
static uint32_t br_t_load;      /* fm1_ms at the last LOAD frame, for BR_LOAD_MS */

/* WHAT THE HOST LAST SAW, and what the instrument holds now. The difference
 * between the two IS the change notification -- there is no list of "things
 * that can change" to keep in step with the parameter table, and no way for
 * a new control to be added and silently not reported. */
static patch_t  br_shadow, br_now;
static uint8_t  br_sub;             /* the host asked to be told */
static uint32_t br_t_scan;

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
    /* APPENDED, never inserted, the way every telemetry rev is: a host that
     * reads the first eight bytes gets the reply it has always got. The two
     * new ones say that the parameter address exists and how many blocks it
     * has, which is enough for a host to decide whether to walk DESCRIBE or
     * fall back to the flat image. BR_PROTO deliberately does NOT move --
     * nothing about the original surface changed, and bumping it would make
     * a host that checks `proto == 1` refuse a device it can still talk to. */
    br_body[8] = BR_FEAT;
    br_body[9] = (uint8_t)FM1_NBLOCK;
    br_send(BR_R_INFO, br_body, 10u);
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
    br_t_load = fm1_ms;         /* br_scan expires an abandoned transfer */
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
    br_t_load = fm1_ms;         /* a transfer that is still arriving is alive */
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

    /* The shadow becomes WHAT THE HOST SENT, not what the instrument ended
     * up holding. The two are not always the same -- patch_apply goes
     * through the setters, which clamp -- and the difference is exactly what
     * a subscribed host needs to hear about and has no other way to learn.
     * Setting the shadow from patch_store here would swallow it; leaving the
     * shadow alone would echo the entire patch straight back. This reports
     * the corrections and nothing else. */
    {
        const uint8_t *s = (const uint8_t *)&br_stage;
        uint8_t *d = (uint8_t *)&br_shadow;
        uint32_t i;
        for (i = 0; i < sizeof(patch_t); i++) d[i] = s[i];
    }
    br_ack(BR_OK);
}

/* Throw the FX pipeline from the host.
 *
 * Nothing is stored and nothing is marked dirty: this is an arrangement of
 * the render, not a property of the sound, and a patch that carried 5.8 ms
 * of latency into whoever loaded it next would be carrying a decision its
 * author never made. Boot comes up with it off, always.
 *
 * The peaks are cleared because they have to be. This moves the load by
 * more than any parameter on the instrument, and a max-hold that kept the
 * previous arrangement's worst block would report the arrangement it was
 * asked to replace. */
static void br_pipe(const uint8_t *b, uint32_t n)
{
    if (n < 1u) { br_ack(BR_E_SIZE); return; }
    fm1_drone_set_pipeline(b[0] ? 1u : 0u);
    telemetry_clear();
    br_ack(BR_OK);
}

/* Not an error when the flash is unknown: settings_save says so itself and
 * the ack carries its answer. */
static void br_save(void)
{
    patch_store(&br_stage);
    if (settings_save(&br_stage, sizeof br_stage) != 0) {
        br_ack(BR_E_STATE);
        return;
    }
    patch_dirty = 0;
    br_ack(BR_OK);
}

/* --- THE DESCRIPTOR DUMP -------------------------------------------------
 *
 * What a host needs before it can build a parameter list without compiling
 * one in. INFO reports three counts and a size; this reports the shape.
 *
 * THREE RECORD TYPES, each TAG + LENGTH + payload so a host can skip a kind
 * it does not know. Every name is LENGTH-PREFIXED and every record ends with
 * whatever the reader does not recognise, so a field appended later costs an
 * old host nothing -- the same append-only rule the telemetry frame follows.
 *
 *   01 BLOCK  id, flags, per, ninst, nctl, namelen, name...
 *   02 CTRL   id, inst, ctl, max, def, kind, cflags, off16, namelen, name...
 *   03 FIELD  off16, len16, namelen, name...
 *
 * THE BYTE OFFSET, AND WHY IT IS IN HERE. A host's model of this instrument
 * is the 687-byte patch image: DUMP returns it, LOAD takes it, and 45 CHANGE
 * reports movement as OFFSETS INTO IT. A descriptor that named a control and
 * could not say which byte of that image it is would leave the host deriving
 * the mapping from fm1_blocks.h -- a mirrored constant, which is the exact
 * thing this whole address exists to delete. So each CTRL record carries the
 * offset, computed by the device from the real patch_t, and a stride change
 * moves it here rather than in anybody's copy of the rule.
 *
 * THE FIELD RECORDS ARE THE REST OF THAT ANSWER. docs/dsp/HOST_CONTROL.md
 * section 3 has stood for a while on "the patch field order is not reported
 * either ... hardcoded in every host, undeclared on the wire, and not covered
 * by the size check -- a reordering that kept the size would pass BR_E_SIZE
 * and land every byte in the wrong parameter". Six records close it: magic,
 * note, on, p, g and fine, each with its real offset and length taken from
 * the struct. A host can now locate every byte of the image, including the
 * parts no triple names -- the magic, the notes, the gates -- and the Q8
 * fractions, which mirror `p` exactly:
 *
 *     fine offset of a voice control = fine.off + (ctrl.off - p.off)
 *
 * They lead every DESCRIBE reply, narrow or whole, because a rule with an
 * exception is a rule somebody gets wrong.
 *
 * ONE CTRL RECORD PER PARAMETER, not one per (block, control). That is more
 * bytes and it is not negotiable, for three reasons the tables themselves
 * impose:
 *
 *   THE NAMES DIFFER PER INSTANCE. "EQ1 FREQ" and "EQ2 FREQ" are different
 *   strings in FM1_PDEF, as are LFO1/LFO2, EN1/EN2, MD1/MD2 and the rest. A
 *   per-block control list would have to invent a naming rule and apply it
 *   to a number -- a second naming table by another name, and a name that
 *   disagrees with the panel is worse than no name at all.
 *
 *   THE DEFAULTS DIFFER PER INSTANCE. The three EQ bands default to 36, 72
 *   and 96 (low, mid, air). OUT1 defaults to DEST OUT and the other three
 *   cables default to unplugged. A host that reset a patch from instance 0's
 *   defaults would plug in three cables nobody asked for.
 *
 *   THE FX SLOT LABELS ARE DYNAMIC. fm1_fx_pname(type, slot, room) is the
 *   panel's own answer, and it changes with the channel's loaded TYPE: slot
 *   2 is DECAY on a reverb, FEEDBK on a delay and BITS on a crusher. On a
 *   reverb the ROOM decides two more -- DAMP is pinned in SHIMMER and SHIMMR
 *   means nothing anywhere else -- so each is reported as "----" when the
 *   loaded type does not use it, exactly as the panel draws it. Those
 *   records carry BR_CF_DYNAMIC, and the KIND comes from FM1_FX_PKIND rather
 *   than from FM1_GDEF's placeholder K_NUM, so a host prints a reverb's
 *   decay in seconds and a crusher's rate in hertz like the instrument does.
 *
 * SO A DYNAMIC NAME IS A SNAPSHOT, and the host is told which ones. When an
 * FX channel's TYPE moves -- which a subscribed host sees as a CHANGE
 * byte -- it re-reads that one block with `DESCRIBE <FX> <channel>`, which
 * is twenty-five records rather than four hundred and ninety-four.
 *
 * No string is copied into a new array anywhere: the records point at
 * FM1_PDEF, FM1_GDEF and FM1_FX_PN, which already hold every name. Flash is
 * 1 MB and this adds no table to it.
 */
#define BR_D_BLOCK   0x01u
#define BR_D_CTRL    0x02u
#define BR_D_FIELD   0x03u

#define BR_CF_DYNAMIC 0x01u     /* the name and kind follow the loaded TYPE */
#define BR_CF_INERT   0x02u     /* ... and this type does not use the slot */

#define BR_NAME_MAX  16u

static uint32_t br_dn;          /* descriptor bytes pending in br_body + 2 */
static uint8_t  br_dseq;
static uint32_t br_dcrc;
static uint8_t  br_dgone;       /* the host stopped draining: give up */

static void br_desc_flush(void)
{
    if (!br_dn || br_dgone) { br_dn = 0; return; }
    br_dcrc = ota_crc16(br_body + 2, br_dn, br_dcrc);
    br_body[0] = br_dseq++;
    br_body[1] = (uint8_t)br_dn;
    if (br_send(BR_R_DESC, br_body, 2u + br_dn) < 0)
        br_dgone = 1;
    br_dn = 0;

    /* LET MIDI THROUGH BETWEEN FRAMES.
     *
     * A whole-instrument DESCRIBE is the longest run in this file: 494
     * records over ~84 consecutive blocking sends, and bridge_service
     * normally sits BETWEEN two midi_service calls, so for the length of
     * the walk nothing drains the EP1 ring. Measured on the device, a full
     * walk took the worst MIDI gap to 148 ms -- notes arriving during it
     * would sit in the ring that whole time.
     *
     * Audio never suffers for this (it is an interrupt; the same run shows
     * 0 late blocks and 0 gaps over 1 ms), but a player holding the keyboard
     * while a plugin enumerates would hear the delay, and enumerating is
     * exactly what a plugin does on connect.
     *
     * One drain per frame rather than per record: the ring holds 64 and a
     * frame is at most BR_CHUNK bytes, so this bounds the gap to a single
     * send instead of the whole walk, without turning a tight loop into a
     * state machine. Safe here because this is the main loop -- the same
     * context midi_service is always called from. */
    midi_service();
}

/* Records are packed end to end and MAY straddle a frame: the host
 * concatenates the payloads and parses the stream, which is one rule rather
 * than two and makes the CRC at the end cover exactly what was parsed. */
static void br_desc_put(const uint8_t *p, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n && !br_dgone; i++) {
        br_body[2u + br_dn++] = p[i];
        if (br_dn == BR_CHUNK) br_desc_flush();
    }
}

/* LENGTH-PREFIXED, so a fixed field can be appended after the name later and
 * a host that does not know about it still finds the name. */
static uint32_t br_desc_name(uint8_t *r, uint32_t w, const char *s)
{
    uint32_t k = 0;
    while (s[k] && k < BR_NAME_MAX) k++;
    r[w++] = (uint8_t)k;
    while (k--) { r[w] = (uint8_t)*s++; w++; }
    return w;
}

/* WHERE A FIELD OF THE PATCH IMAGE SITS, measured off the real struct rather
 * than recomputed from the counts. A reordering of patch_t moves these and
 * cannot move a host's assumption, which is the failure the size check
 * cannot catch. */
#define BR_OFF_OF(m) \
    ((uint32_t)((const uint8_t *)&(m) - (const uint8_t *)&br_stage))

static void br_desc_field(uint32_t off, uint32_t len, const char *name)
{
    uint8_t r[16u + BR_NAME_MAX];
    uint32_t w = 2;

    r[w++] = (uint8_t)(off & 0xFFu);
    r[w++] = (uint8_t)(off >> 8);
    r[w++] = (uint8_t)(len & 0xFFu);
    r[w++] = (uint8_t)(len >> 8);
    w = br_desc_name(r, w, name);
    r[0] = BR_D_FIELD;
    r[1] = (uint8_t)(w - 2u);
    br_desc_put(r, w);
}

static void br_desc_layout(void)
{
    br_desc_field(BR_OFF_OF(br_stage.magic),      sizeof br_stage.magic, "magic");
    br_desc_field(BR_OFF_OF(br_stage.note[0]),    sizeof br_stage.note,  "note");
    br_desc_field(BR_OFF_OF(br_stage.on[0]),      sizeof br_stage.on,    "on");
    br_desc_field(BR_OFF_OF(br_stage.p[0][0]),    sizeof br_stage.p,     "p");
    br_desc_field(BR_OFF_OF(br_stage.g[0]),       sizeof br_stage.g,     "g");
    br_desc_field(BR_OFF_OF(br_stage.fine[0][0]), sizeof br_stage.fine,  "fine");
}

static void br_desc_block(uint8_t id)
{
    const fm1_block_t *b = &FM1_BLOCK[id];
    uint8_t r[16u + BR_NAME_MAX];
    uint32_t w = 2;

    r[w++] = id;
    r[w++] = b->flags;
    r[w++] = b->per;
    r[w++] = b->ninst;
    r[w++] = b->nctl;
    w = br_desc_name(r, w, b->name);
    r[0] = BR_D_BLOCK;
    r[1] = (uint8_t)(w - 2u);
    br_desc_put(r, w);
}

static void br_desc_ctrl(uint8_t id, uint8_t inst, uint8_t ctl)
{
    const fm1_pdef_t *d;
    const char *nm;
    uint8_t r[16u + BR_NAME_MAX];
    uint8_t voice, kind, cf = 0;
    uint16_t idx;
    uint32_t w = 2, off;

    if (!fm1_block_addr(id, inst, ctl, &voice, &idx)) return;
    if (FM1_BLOCK_IS_VOICE(id))
        off = BR_OFF_OF(br_stage.p[0][0]) + (uint32_t)voice * FD_NPARAM + idx;
    else
        off = BR_OFF_OF(br_stage.g[0]) + idx;
    d = FM1_BLOCK_IS_VOICE(id) ? &FM1_PDEF[idx] : &FM1_GDEF[idx];
    nm = d->name;
    kind = d->kind;

    /* The one place a name is not simply the table's. ui_fx_type and
     * ui_fx_room are the SAME two reads the FX page and the matrix target
     * use, so a descriptor and the screen cannot disagree about what is
     * loaded in a channel. */
    if (id == FM1_B_FX && ctl >= G_FX_P1) {
        uint8_t t = ui_fx_type(inst), slot = (uint8_t)(ctl - G_FX_P1);
        nm = fm1_fx_pname(t, slot, ui_fx_room(inst));
        kind = FM1_FX_PKIND[t][slot];
        cf = BR_CF_DYNAMIC;
        if (nm[0] == '-') cf |= BR_CF_INERT;
    }

    r[w++] = id;
    r[w++] = inst;
    r[w++] = ctl;
    r[w++] = d->max;
    r[w++] = d->def;
    r[w++] = kind;
    r[w++] = cf;
    r[w++] = (uint8_t)(off & 0xFFu);
    r[w++] = (uint8_t)(off >> 8);
    w = br_desc_name(r, w, nm);
    r[0] = BR_D_CTRL;
    r[1] = (uint8_t)(w - 2u);
    br_desc_put(r, w);
}

/* The whole instrument, one block, or one instance of one block.
 *
 * The narrow forms are what keeps the dynamic names cheap to refresh: a
 * TYPE change costs one block, not the whole walk. */
static void br_describe(const uint8_t *b, uint32_t n)
{
    uint32_t blk, blk0 = 0, blk1 = (uint32_t)FM1_NBLOCK;
    uint32_t i0 = 0, i1 = 0xFFFFu;

    if (n >= 1u) {
        if (b[0] >= (uint8_t)FM1_NBLOCK) { br_ack(BR_E_ADDR); return; }
        blk0 = b[0];
        blk1 = blk0 + 1u;
        if (n >= 2u) {
            if (b[1] >= FM1_BLOCK[blk0].ninst) { br_ack(BR_E_ADDR); return; }
            i0 = b[1];
            i1 = i0 + 1u;
        }
    }

    br_dn = 0; br_dseq = 0; br_dcrc = 0; br_dgone = 0;

    /* The image's own shape first, every time. 72 bytes, and it is what lets
     * a host turn a CHANGE offset back into a control -- or find the parts
     * no triple names at all. */
    br_desc_layout();

    for (blk = blk0; blk < blk1 && !br_dgone; blk++) {
        const fm1_block_t *bd = &FM1_BLOCK[blk];
        uint32_t hi = i1 < bd->ninst ? i1 : bd->ninst;
        uint32_t inst, ctl;
        br_desc_block((uint8_t)blk);
        for (inst = i0; inst < hi && !br_dgone; inst++)
            for (ctl = 0; ctl < bd->nctl; ctl++)
                br_desc_ctrl((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl);
    }
    br_desc_flush();
    if (br_dgone) return;           /* the host went away mid-walk */

    br_body[0] = (uint8_t)(br_dcrc & 0xFFu);
    br_body[1] = (uint8_t)(br_dcrc >> 8);
    br_send(BR_R_END, br_body, 2u);
}

/* --- ONE PARAMETER, BY TRIPLE ---------------------------------------------
 *
 * The reply to a SET is the value AFTER the setter has had it, not an ack.
 * Drone::SetParam and Drone::SetGlobal clamp to FM1_PDEF/FM1_GDEF's max
 * exactly as a knob does, and a host that wrote 200 into a 0..9 destination
 * needs to know it holds 9 -- in the same round trip, not after a second
 * question. GET and SET therefore answer with the same frame.
 *
 * It takes the SAME path a CC takes: the target is set, a bit is marked, and
 * Render lands the value at the top of the next block. No patch_apply, no
 * snap, no re-trigger of the gates -- which is what made LOAD unusable for
 * automation.
 *
 * midi_dirty, not patch_dirty, for the same reason fm1_drone_midi_cc sets
 * only midi_dirty: a host writing a parameter is a controller moving, and
 * the instrument does not start owing flash a write because a DAW moved a
 * fader. Nothing here can provoke a save.
 */
static void br_param(const uint8_t *b, uint32_t n, int write)
{
    uint8_t blk, inst, ctl, value = 0, voice;
    uint16_t idx;

    if (n < (write ? 4u : 3u)) { br_ack(BR_E_SIZE); return; }
    blk = b[0]; inst = b[1]; ctl = b[2];
    if (write) value = b[3];

    if (!fm1_block_addr(blk, inst, ctl, &voice, &idx)) {
        br_ack(BR_E_ADDR);
        return;
    }

    if (FM1_BLOCK_IS_VOICE(blk)) {
        if (write) fm1_drone_set_param(voice, (uint8_t)idx, value);
        value = fm1_drone_get_param(voice, (uint8_t)idx);
    } else {
        if (write) fm1_drone_set_global(idx, value);
        value = fm1_drone_get_global(idx);
    }
    if (write) midi_dirty = 1;

    br_body[0] = blk;
    br_body[1] = inst;
    br_body[2] = ctl;
    br_body[3] = value;
    br_send(BR_R_PARAM, br_body, 4u);
}

static void br_subscribe(const uint8_t *b, uint32_t n)
{
    if (n < 1u) { br_ack(BR_E_SIZE); return; }
    br_sub = b[0] ? 1u : 0u;
    /* Subscribing starts from AGREEMENT. The shadow is set to what the
     * instrument holds right now, so the host is told about what happens
     * next rather than handed the whole patch as six hundred bytes of
     * "change" it already has from the dump it just did. */
    if (br_sub) {
        patch_store(&br_shadow);
        br_t_scan = fm1_ms;
    }
    br_ack(BR_OK);
}

/* --- TELEMETRY: the counters, read by a computer -------------------------
 *
 * Every performance number in this project so far has required the owner to
 * walk to the instrument, open GLO/BENCH and read a screen. That is how a
 * change estimated at one or two points of CPU came to be merged and only
 * later measured at ten, how a stale 96% in a document outlived the owner's
 * live 85%, and how a twenty-fold improvement in MIDI service latency
 * shipped with nobody able to demonstrate it. The instrument already COUNTS
 * all of it. It was simply not reachable from the other end of the cable.
 *
 * RAW TICKS, NOT A PERCENTAGE, for the load figures. A percentage needs a
 * budget, a budget needs the real block size and the real clock, and the
 * only clock this firmware can honestly name is the 24 MHz CRYSTAL behind
 * TIMER4 (hal/fm1_time.h). The 240 MHz core figure everything else is quoted
 * against is marked "[community]" in docs/HARDWARE_ARCHITECTURE.md and this
 * firmware sets no PLL -- drone_bench_measure_mips exists precisely because
 * nobody knows it. So the frame carries ticks, the frame count they were
 * spent on, the tick rate and the sample rate, and the host divides. It
 * computes the percentage with the SAME integer expression ui_draw_load
 * uses -- ticks * 441 / (2400 * n) -- so a number printed on the host and a
 * number on the screen are the same number, not two estimates that agree.
 * Nothing here invents a core clock. Both MIPS figures are shipped as
 * measured so the host can say what the chip was doing, not assume it.
 *
 * WHAT IS ALSO IN HERE, because each of them is one byte and each would
 * have caught one of the mistakes above:
 *
 *   BENCH LEVEL   which built-in load test is loaded. A CPU figure without
 *                 the patch behind it is the 96%-versus-85% argument, and
 *                 this is the only patch identity both ends can agree on
 *                 without the host dumping six hundred bytes.
 *   BLOCKS        how many blocks the peak was taken over. A peak read one
 *                 block after a reset is not the same claim as one read
 *                 after ten seconds, and they print identically otherwise.
 *   CPU1 / SPLIT  whether the second core came up and what was asked of it.
 *                 A measurement taken with one core and compared against one
 *                 taken with two is not a comparison.
 *   TELE TICKS    what the PREVIOUS telemetry call cost, measured, so the
 *                 host can see how much of a MIDI gap this command is
 *                 itself responsible for rather than being told it is small.
 *
 * COST, and whether asking distorts the answer. The handler reads fifteen
 * words and sends one frame; the send is ota_wire_send, which blocks while
 * the USB queue drains and is the whole of the expense. It runs in
 * bridge_service, in the main loop, between two midi_service calls -- so a
 * telemetry request DOES widen the next MIDI gap by roughly its own
 * duration. That is why the cost is reported rather than asserted: poll once
 * a second and the contribution is a tenth of a percent of the window and
 * visibly smaller than tele_ticks; poll in a tight loop and the gap figure
 * becomes a measurement of this command. The honest procedure is CLEAR,
 * play, read -- which is why one call does both.
 *
 * It takes no locks, allocates nothing and changes no audio state, so it is
 * safe while the instrument is playing and while a host is SUBSCRIBEd: it
 * borrows br_body for the length of one send, and br_scan has already
 * finished with it by the time bridge_service is next entered.
 *
 * TORN READS. drone.c argues that a torn read of a single 32-bit word on
 * this chip is not a thing, and that argument still holds -- but five of
 * these words are written by the audio ISR and a SET of five is not one
 * word. The ISR can land between two of the reads and hand back the last
 * block's ticks beside the next block's frame count. Today that is
 * unobservable because HALF_FRAMES is a constant 256, which is also exactly
 * the kind of accident that stops being true quietly. So the five are read
 * under a seqlock on load_blocks, which the ISR increments every block: if
 * the counter is unmoved across the reads, no block completed inside them
 * and the five are one generation. Bounded to three attempts, because a
 * retry loop in the main loop is a worse failure than a stale sample, and
 * three misses in a row means the ISR is firing faster than fifteen loads
 * can run, which it is not.
 *
 * THE INPUT PATH, added at rev 2. The figures above describe what the
 * instrument SPENDS; these describe what it is ASKED TO ABSORB, which is a
 * question none of them could answer. The reported fault -- "the device
 * handles MIDI slower than it's coming in" -- is a throughput claim, and
 * throughput needs a numerator and a denominator from the same window:
 * RX against PROCESSED, and both against the two ways the path can fail.
 *
 * It can fail in exactly two ways and they are NOT the same fault:
 *
 *   DROPPED   the ring was full and an event was thrown away. Data lost,
 *             silently, which until rev 2 nothing counted. The fix would be
 *             a deeper ring or a faster drain.
 *   HELD      the EP1 guard refused the packet for want of room and the host
 *             was NAKed. Data kept, but LATE -- and delivered in a bunch when
 *             room appears, so a steady CC lane reaches the engine as steps.
 *             The fix is a faster drain or a cheaper per-event cost; a deeper
 *             ring only buys a longer queue to be late in.
 *
 * Given EP1_ROOM, the first of those is currently unreachable on the USB path
 * (the argument is at ep1_take in usb.c), so a zero DROPPED is the expected
 * reading and a non-zero one is news. Both are shipped anyway: a counter that
 * is only added once the bug is suspected is a counter that is missing on the
 * day it would have settled the question.
 *
 * SERVICE PEAK and BURST PEAK separate the two things a slow drain can mean.
 * The gap figure already above says how long events waited; it cannot say
 * whether they waited because the main loop was painting or because applying
 * them is expensive. Service peak is the cost of the work alone, burst peak
 * the count it was spread over, and the host divides for a cost per event.
 * HIGH-WATER is the ring's own verdict: a depth that never approaches MQ
 * while HELD climbs is the guard working as designed, not an overrun.
 *
 * THE SCHEDULE, added at rev 3. Rev 2 answered "what is the instrument asked
 * to absorb"; this answers "what is the audio render competing with", which
 * is the question behind the only fault report that was never reproducible
 * from a counter: single samples dropping out, worse while menus and knobs
 * are moving, with every effect switched off.
 *
 * It needed four numbers that did not exist, and one that did and was never
 * sent:
 *
 *   LATE BLOCKS   the DMA overtook the writer. This is a dropout, counted,
 *                 and until now the only evidence of one was a person
 *                 saying they heard it. Everything else in this group is
 *                 diagnosis; this is the symptom.
 *   ISR ENTRY LAG how long the audio ISR waited once the hardware said a
 *                 half was free -- the price of the 10 kHz timer outranking
 *                 it, and nothing else. It is the number the priority
 *                 question turns on, and it is FALSIFIABLE: invert the two
 *                 priorities and it must go to zero.
 *   T5 PEAK       the worst single 10 kHz tick. The LED glow pulse busy-waits
 *                 inside that handler (fm1_input.h, FM1_GLOW_NS ~4 us of
 *                 every 100), so this is where a cost that has only ever been
 *                 argued from the source becomes a measurement.
 *   T5 IN AUDIO   how many of those ticks landed inside a render. Multiply by
 *                 the peak for an upper bound on what the timer takes out of
 *                 a block, which is the "about 4%" claim with a number under
 *                 it.
 *   C1 WAIT MAX   the longest core 0 ever waited for core 1 on a block.
 *                 fm1_cpu1.h has maintained it since the second core was
 *                 brought up and nothing has ever read it -- so the split's
 *                 worst case has never been reported, only its average
 *                 effect on the load figure.
 *
 * And two that bound the cost of changing any of it:
 *
 *   T5 GAP PEAK   the worst interval between two 10 kHz ticks. It is here
 *                 because it is the number that would CONDEMN the obvious
 *                 fix. A pending interrupt is one bit: put the timer below
 *                 audio and the ticks lost during a 5 ms render coalesce
 *                 into one, so the key matrix -- whose debounce is counted
 *                 in scan frames, not milliseconds -- slows by whatever this
 *                 reads. At ~2400 ticks it is costing nothing; at a block's
 *                 worth it has stopped the panel for a block.
 *   UAC MISSED    an IN token that found no packet queued. The USB-audio
 *                 endpoint holds exactly one packet and the host asks every
 *                 millisecond, so this is what goes wrong if the timer ever
 *                 stops being able to run inside a render.
 */
/* rev 4 appends the FX pipeline's two flags. Appended, never inserted: the
 * host checks `len >= what I know` and reads the fields it has names for,
 * so an older tool keeps working against a newer instrument. */
/* rev 5 appends the gap's WITNESS and three counters that were already being
 * kept and never sent.
 *
 * t5_gap_peak has read 17.5 ms since it existed, and a peak with nothing
 * beside it cannot distinguish a `cli` held too long from a spin on a
 * peripheral that stopped answering from a wait on the second core -- which
 * are three different fixes. GAP WHERE and GAP IN name the function, GAP
 * COUNT says how often, GAP AT says when, and the three timeout counters say
 * whether a peripheral gave up in the same window.
 *
 * Appended, never inserted, exactly as rev 4 was: a rev-4 host reads the
 * first 106 bytes of a rev-5 frame and is none the wiser. */
/* rev 6 appends what a SAVE costs, which is the only number that turns the
 * witness above from a suspect into a verdict. */
#define BR_TELE_REV  6u
#define BR_T_CLEAR   0x01u          /* zero the peaks AFTER sampling them */

static uint32_t br_tele_ticks;      /* what the last TELEMETRY call cost */

static uint32_t br_w32(uint8_t *b, uint32_t w, uint32_t v)
{
    b[w++] = (uint8_t)(v & 0xFFu);
    b[w++] = (uint8_t)((v >> 8) & 0xFFu);
    b[w++] = (uint8_t)((v >> 16) & 0xFFu);
    b[w++] = (uint8_t)((v >> 24) & 0xFFu);
    return w;
}

static uint32_t br_w16(uint8_t *b, uint32_t w, uint32_t v)
{
    b[w++] = (uint8_t)(v & 0xFFu);
    b[w++] = (uint8_t)((v >> 8) & 0xFFu);
    return w;
}

static void br_telemetry(const uint8_t *b, uint32_t n)
{
    uint32_t t0 = fm1_ticks();
    uint32_t lt = 0, lp = 0, lf = 0, lpf = 0, lb = 0;
    uint32_t w = 0, tries;
    uint8_t flags = n ? b[0] : 0u;

    for (tries = 0; tries < 3u; tries++) {
        uint32_t gen = load_blocks;
        lt  = load_ticks;
        lf  = load_frames;
        lp  = load_peak;
        lpf = load_peak_frames;
        lb  = gen;
        if (load_blocks == gen) break;  /* no block completed inside the read */
    }

    br_body[w++] = BR_TELE_REV;
    w = br_w32(br_body, w, lt);             /* the last block, 24 MHz ticks */
    w = br_w32(br_body, w, lp);             /* the worst since the clear */
    w = br_w16(br_body, w, lf);             /* frames in the last block */
    w = br_w16(br_body, w, lpf);            /* frames in the worst block */
    w = br_w32(br_body, w, lb);             /* blocks since the clear */
    w = br_w32(br_body, w, midi_gap_peak);  /* worst undrained MIDI window */
    w = br_w32(br_body, w, paint_peak);     /* worst single repaint */
    w = br_w32(br_body, w, br_tele_ticks);  /* what the LAST of these cost */
    br_body[w++] = (uint8_t)FM1_TICKS_PER_US;   /* 24: the crystal, not the core */
    w = br_w32(br_body, w, FS);                 /* the budget's denominator */
    w = br_w16(br_body, w, drone_bench_mips_x10());  /* mixed loop, tenths */
    w = br_w16(br_body, w, drone_bench_peak_x10());  /* ALU loop, tenths */
    br_body[w++] = drone_bench_level();
    br_body[w++] = (uint8_t)BM_NLEVELS;
    br_body[w++] = fm1_drone_split();       /* voices kept on this core */
    br_body[w++] = (uint8_t)NV;
    br_body[w++] = fm1_cpu1_state();        /* 0 never started, 1 up, 2/3 bad */
    w = br_w32(br_body, w, fm1_c1_trace);
    w = br_w32(br_body, w, fm1_ms);         /* uptime, for "is this the same run" */
    br_body[w++] = (uint8_t)(patch_dirty ? 1u : 0u);

    /* The input path (rev 2), sampled before the clear below like everything
     * else in this frame. Raw counts and raw ticks: the host divides. */
    w = br_w32(br_body, w, midi_rx_cnt);     /* events accepted into the ring */
    w = br_w32(br_body, w, midi_proc);       /* events applied by midi_service */
    w = br_w32(br_body, w, midi_drop_cnt);   /* LOST: the ring was full */
    w = br_w32(br_body, w, usb.rx_held);     /* LATE: EP1 packets NAKed for room */
    w = br_w32(br_body, w, midi_svc_peak);   /* worst single drain, ticks */
    w = br_w16(br_body, w, midi_burst_peak > 0xFFFFu ? 0xFFFFu : midi_burst_peak);
    br_body[w++] = (uint8_t)midi_hw;         /* deepest the ring has been ... */
    br_body[w++] = (uint8_t)MQ;              /* ... out of this, so a resize is visible */

    /* The schedule (rev 3): what the render competes with, and whether it
     * ever lost. Raw ticks and raw counts, like everything above. */
    w = br_w32(br_body, w, late_blocks);     /* THE DROPOUT: the DMA overtook the fill */
    w = br_w32(br_body, w, isr_entry_lag);   /* worst ALNK0 pending -> audio ISR entry */
    w = br_w32(br_body, w, t5_peak);         /* worst single 10 kHz tick */
    w = br_w32(br_body, w, t5_in_audio);     /* ticks that landed inside a render */
    w = br_w32(br_body, w, t5_gap_peak);     /* worst gap between two ticks */
    w = br_w32(br_body, w, fm1_c1_wait_max); /* longest core 0 waited for core 1 */
    w = br_w32(br_body, w, uac.missed);      /* IN tokens that found nothing queued */

    /* The FX pipeline (rev 4). Two flags, because "asked for" and "actually
     * happened" are different questions and only the second one tells you
     * whether 5.804 ms of latency is being paid. */
    br_body[w++] = fm1_drone_pipeline();
    br_body[w++] = fm1_drone_pipe_live();

    /* The gap's witness (rev 5). */
    w = br_w32(br_body, w, t5_gap_big);       /* gaps past 1 ms since the clear */
    w = br_w32(br_body, w, t5_gap_last);      /* the most recent of them, ticks */
    w = br_w32(br_body, w, t5_gap_where);     /* the main loop's crumb at that moment */
    w = br_w32(br_body, w, t5_gap_wisr);      /* the audio ISR's (0 = not rendering) */
    w = br_w32(br_body, w, t5_gap_ms);        /* when, as uptime ms */
    w = br_w32(br_body, w, fm1_lcd_timeouts); /* fm1_lcd_wait gave up on the panel */
    w = br_w32(br_body, w, fm1_p33_timeouts); /* a P33 register access gave up */
    w = br_w32(br_body, w, fm1_c1_mb.bad);    /* jobs core 1 refused to run */

    /* What a save costs (rev 6), with the interrupts off throughout. */
    w = br_w32(br_body, w, st_saves);         /* saves since the clear */
    w = br_w32(br_body, w, st_erase_us);      /* the last sector erase, us */
    w = br_w32(br_body, w, st_prog_us);       /* its page programs, together, us */
    w = br_w32(br_body, w, st_save_ticks);    /* the whole call, ticks */
    /* And the gate the auto-save now has to get through: how long the output
     * has been under the floor. Sent because the save itself cannot be
     * provoked from a host while the instrument is sounding -- which is the
     * whole point of the gate -- so this is the only way to see from here
     * that the condition is doing its job. */
    w = br_w32(br_body, w, fm1_ms - t_loud);

    /* CLEARED AFTER SAMPLING, never instead of it. One round trip is then
     * both "what did the last window cost" and "start a new window", which
     * is what a watch loop wants and what keeps the clear from needing a
     * second frame of its own in the middle of a measurement. */
    if (flags & BR_T_CLEAR)
        telemetry_clear();      /* which now also clears the schedule counters */

    br_send(BR_R_TELE, br_body, w);

    /* Measured last, and reported NEXT time, because the send is most of it
     * and the send has to have happened. */
    br_tele_ticks = fm1_ticks() - t0;
}

/* WHAT CHANGED SINCE THE HOST LAST HEARD, as runs of patch bytes.
 *
 * Deltas over the patch image rather than (parameter, value) pairs, because
 * the host already has that image -- it is what a dump returns and what a
 * load takes -- and the layout it needs to read them is the three numbers
 * INFO already gave it. One format, used three ways.
 *
 * Bounded per tick. A preset recalled on the instrument changes nearly the
 * whole patch, and sending six hundred bytes from one poll would stall the
 * main loop behind a USB queue; what does not fit is simply still different
 * next time round, because the shadow only advances over what was sent.
 */
static void br_scan(void)
{
    const uint8_t *now = (const uint8_t *)&br_now;
    uint8_t *was = (uint8_t *)&br_shadow;
    uint32_t n = sizeof(patch_t), i = 0, w = 0;

    /* Not while a load is in flight: the staging buffer is only half a
     * patch, and the instrument is about to change wholesale anyway.
     *
     * BUT A LOAD IN FLIGHT MUST EXPIRE. br_loading was set by LOAD_BEGIN and
     * cleared only by LOAD_END, so a transfer that never finished -- a host
     * that hit BR_E_SEQ and gave up, one closed mid-send, two hosts
     * interleaving LOADs -- left this flag set for ever and took the whole
     * subscription down with it. Silently: no timeout, no error, CHANGE
     * simply never arrived again until the instrument was power cycled. A
     * plugin that reconnects and waits for CHANGE would hang on a device
     * that looks perfectly healthy from every other angle.
     *
     * A host sends 687 bytes in a few milliseconds, so seconds of silence
     * means it is gone. Abandoning costs only the staging buffer, which the
     * next LOAD_BEGIN resets anyway along with br_got and br_seq, and the
     * live patch was never at risk: nothing reaches patch_apply until
     * LOAD_END has checked the CRC over a complete image. */
    if (br_loading && fm1_ms - br_t_load > BR_LOAD_MS)
        br_loading = 0;

    if (!br_sub || br_loading)
        return;
    if (fm1_ms - br_t_scan < BR_SCAN_MS)
        return;
    br_t_scan = fm1_ms;

    patch_store(&br_now);

    while (i < n && w + 4u <= BR_DELTA_MAX) {
        uint32_t s, k, j;
        if (was[i] == now[i]) { i++; continue; }
        s = i;
        while (i < n && was[i] != now[i]) i++;
        k = i - s;
        if (k > BR_DELTA_MAX - w - 3u)
            k = BR_DELTA_MAX - w - 3u;      /* the rest keeps for next tick */
        br_body[w++] = (uint8_t)(s & 0xFFu);
        br_body[w++] = (uint8_t)(s >> 8);
        br_body[w++] = (uint8_t)k;
        for (j = 0; j < k; j++) {
            br_body[w++] = now[s + j];
            was[s + j] = now[s + j];        /* only what is actually sent */
        }
        i = s + k;
    }

    /* A send that fails means the host is gone -- the port is unconfigured
     * or its queue has stopped draining. Carrying on would block the main
     * loop for half a second every poll, so the subscription lapses and the
     * instrument goes back to costing nothing. */
    if (w && br_send(BR_R_CHANGE, br_body, w) < 0)
        br_sub = 0;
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
    case BR_C_SUBSCRIBE:  br_subscribe(br_body, bn);  break;
    case BR_C_TELEMETRY:  br_telemetry(br_body, bn);  break;
    case BR_C_PIPE:       br_pipe(br_body, bn);       break;
    case BR_C_SAVE:       br_save();                  break;
    case BR_C_DESCRIBE:   br_describe(br_body, bn);   break;
    case BR_C_PARAM_GET:  br_param(br_body, bn, 0);   break;
    case BR_C_PARAM_SET:  br_param(br_body, bn, 1);   break;
    default: break;                 /* a command from a newer host: ignored */
    }
}

/* The bridge's whole main-loop share: take a frame if one is ours, then tell
 * the host anything that has moved since it last heard. */
static void bridge_poll(void)
{
    bridge_service();
    br_scan();
}
