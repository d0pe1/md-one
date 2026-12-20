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
/* WRITE THE PATCH NOW, the same thing SHIFT + PATCH does.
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

/* 49 PC -- "a program change arrived, send me that slot".
 *
 * UNSOLICITED, like 45 CHANGE, and for the same reason: the device is the
 * only one that can see the message. The librarian lives in the plugin, so
 * the device cannot answer a program change by itself; it reports the number
 * and waits for a LOAD carrying a commit policy. Body is [program, channel].
 *
 * A host that does not know this opcode ignores it, which is exactly the old
 * behaviour -- program changes did nothing at all before today. */
#define BR_R_PC         0x49u

/* What this instrument can do beyond the original six commands, reported as
 * the ninth byte of INFO. A host that reads eight bytes and stops is a host
 * that sees proto 1 and the original surface, which is correct for it. */
#define BR_FEAT_PARAM   0x01u       /* DESCRIBE, PARAM_GET, PARAM_SET */
/* 04 ESET records in the descriptor stream, a label-set reference appended to
 * every 02 CTRL, and a descriptor revision in INFO bytes 10-11. A host that
 * reads nine bytes of INFO and stops sees exactly what it saw before. */
#define BR_FEAT_ENUM    0x02u
/* 05 VSET records in the descriptor stream, and a value-set reference
 * appended to every 02 CTRL after the label-set one. A host that reads the
 * name and the first appended byte and stops sees exactly what it saw
 * before -- the same append-only rule, one byte further on. */
#define BR_FEAT_UNIT    0x04u
#define BR_FEAT         (BR_FEAT_PARAM | BR_FEAT_ENUM | BR_FEAT_UNIT)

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

/* --- THE STAGED LOAD -----------------------------------------------------
 *
 * br_stage was always a staging buffer -- a LOAD has assembled the whole
 * image there and checked its CRC before a byte of it reached the
 * instrument, since long before any of this. A quantised patch change is
 * therefore not a new buffer, it is a DEFERRED APPLY: hold the bytes that
 * are already held, and land them on a pulse instead of on arrival.
 *
 * THE POLICY RIDES ON LOAD_BEGIN rather than living in a global or on a
 * page. It is a rig decision ("my clips launch on the bar, land it there"),
 * not a property of a sound, so storing it in the patch would mean a patch
 * could change the timing of the next patch change -- and would have cost a
 * PATCH_MAGIC bump on the same day as the last one. The plugin owns it,
 * keeps it with the DAW session where the rest of the bank state lives, and
 * sends it with every push.
 *
 * 0xFF MEANS THE HOST DID NOT SAY, which is how every build before this one
 * speaks. That path is bit-for-bit the old behaviour: patch_apply, notes and
 * gates and all. A policy byte present is the host declaring "this is a live
 * patch change", and only then does the no-restrike path run. An old plugin
 * therefore cannot accidentally acquire new semantics. */
#define BR_Q_ABSENT 0xFFu
static uint8_t  br_commit_q = BR_Q_ABSENT;
static uint8_t  br_staged;          /* br_stage holds a patch awaiting a pulse */
static uint8_t  br_pc_req;          /* 0 = none, else 1 + program */
static uint8_t  br_pc_req_ch;
static uint32_t br_t_load;      /* fm1_ms at the last LOAD frame, for BR_LOAD_MS */

/* WHAT THE HOST LAST SAW, and what the instrument holds now. The difference
 * between the two IS the change notification -- there is no list of "things
 * that can change" to keep in step with the parameter table, and no way for
 * a new control to be added and silently not reported. */
static patch_t  br_shadow, br_now;
static uint8_t  br_sub;             /* the host asked to be told */
static uint32_t br_t_scan;

/* The descriptor set's revision, defined with the descriptor dump below and
 * reported by INFO above it. Forward-declared rather than reordered: HELLO
 * belongs at the top of this file with the rest of the original surface. */
static uint16_t br_desc_rev(void);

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
    /* THE DESCRIPTOR SET'S REVISION, so a cached profile can be validated
     * without walking the instrument.
     *
     * A plugin caches the 494-record walk to disk and had no way to ask
     * whether the cache still describes the firmware it is talking to. The
     * counts above cannot answer it: a renamed control, a changed default, a
     * kind that became an enumeration, a parameter swapped for another in the
     * same slot -- none of those moves NPARAM, NGPARAM or sizeof(patch_t),
     * and all of them make a cached profile wrong.
     *
     * IT IS A DIGEST OF THE WALK ITSELF, not a number somebody has to
     * remember to bump. br_desc_rev runs the real br_desc_* emitters with the
     * frame buffer swapped for a CRC, so every byte a host could cache is in
     * it -- the field records, the block records, every control's triple,
     * max, default, kind, flags, offset and name, every label set and every
     * member name. There is no second declaration to forget, which is the
     * whole of the argument: a revision that CAN go stale silently is worse
     * than none, because a host would trust it. */
    {
        uint16_t rev = br_desc_rev();
        br_body[10] = (uint8_t)(rev & 0xFFu);
        br_body[11] = (uint8_t)(rev >> 8);
    }
    /* WHICH UNIT THIS IS, appended for the same reason and in the same way.
     *
     * Everything above describes the firmware BUILD. Two FM-1s flashed from
     * one image answer all of it identically, including the identity string
     * the host checks before it writes anything -- that string says the unit
     * is an MD-One, and cannot say WHICH MD-One. This can: it is the flash
     * part's factory UID, it names the box rather than the software on it,
     * and it survives a reflash.
     *
     * DELIBERATELY NOT IN THE FELUCCA IDENTITY REPLY (src/ota.c, cmd 0x11),
     * which would have been the obvious place. That reply is the VENDOR's
     * wire format: the vendor's flasher parses it, and so does the update
     * loader that is the recovery path when a flash goes wrong. Both of our
     * own parsers require it to be exactly 34 bytes, which is a fair hint
     * that a third-party one does too. Growing a format whose other readers
     * cannot be tested, to carry a field that is ours alone, would be
     * risking the rescue path to save defining a field here -- where the
     * protocol is ours, the manufacturer ID is the non-commercial 0x7D, and
     * growth is already a solved and documented problem.
     *
     * ZEROS MEAN NO UID, not a unit called zero. A part that does not answer
     * 0x4B, and a build older than this one, are the same thing to a host:
     * fall back to telling units apart by port name, which is what it did
     * before this field existed. */
    {
        uint32_t i;
        for (i = 0; i < 16u; i++)
            br_body[12u + i] = fm1_uid_ok ? fm1_uid[i] : 0u;
    }
    br_send(BR_R_INFO, br_body, 28u);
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
    /* An optional third byte: the commit policy for this load. Absent is how
     * every host before today speaks, and means "apply it the moment it
     * lands", which is what they have always got. */
    /* PRESENCE decides which semantics apply; the VALUE only decides when.
     * An out-of-range policy is a host bug, and the safe reading of it is
     * "now" -- not "absent", which would quietly promote a live patch change
     * back to the restriking path and make a buggy host sound broken in a
     * way that points nowhere near the bug. */
    br_commit_q = n < 3u                        ? BR_Q_ABSENT
                : b[2] < (uint8_t)FM1_CQ_NMODES ? b[2]
                                                : (uint8_t)FM1_CQ_NOW;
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

    /* THREE OUTCOMES, and which one runs is decided by the host's policy
     * byte and by whether the transport can actually name a bar line.
     *
     *   absent        patch_apply, notes and gates and all. The old path,
     *                 untouched, for every host that predates this.
     *   present, armed    hold it. The pulse handler in drone.c lands it.
     *   present, not armed  land it now, but through patch_apply_pc: a live
     *                 patch change that happens to be immediate is still a
     *                 live patch change and must not restrike.
     *
     * fm1_transport_arm answers the middle question honestly: it refuses to
     * arm when the policy is IMMEDIATE, when the transport is stopped, or
     * when no Start or SPP has ever said where the bar is. That last case is
     * the device plugged in mid-set, and committing immediately is the right
     * answer to it -- quantising to a phase nobody else shares would be
     * worse than not quantising at all. */
    if (br_commit_q == BR_Q_ABSENT) {
        br_staged = 0;
        patch_apply(&br_stage);
    } else if (fm1_transport_arm(&xport, br_commit_q)) {
        br_staged = 0;
        patch_apply_pc(&br_stage);
    } else {
        br_staged = 1;                  /* the next boundary lands it */
    }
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

/* Land a patch that has been held waiting for a boundary.
 *
 * Called from the clock handler in drone.c, on the pulse that crossed the
 * line -- which is the only place it can be called from without handing back
 * the arrival jitter that counting pulses was for.
 *
 * Idempotent on purpose: Stop fires any pending commit, and a Stop arriving
 * in the same drain as the pulse that was already due would otherwise apply
 * the same patch twice. The second call finds br_staged clear and does
 * nothing. */
static void br_commit_staged(void)
{
    if (!br_staged)
        return;
    br_staged = 0;
    patch_apply_pc(&br_stage);
    redraw_req = 1;
}

/* A program change arrived. Record it; br_scan sends it.
 *
 * NOT SENT FROM HERE, and that matters. This is called from inside the MIDI
 * drain, and br_send blocks while the USB queue empties -- so sending here
 * would stall the drain, which is the one loop that must not stall: it is
 * what places note timing. The report instead goes out at the top of
 * br_scan on the next poll, a fraction of a millisecond later, which costs
 * nothing when the thing it is asking for has a whole bar to arrive.
 *
 * A second program change before the first has been answered REPLACES it.
 * Somebody who presses two pads wants the second patch, and a queue of
 * stale requests is a queue of patches nobody asked for any more. */
static void br_pc_arrived(uint8_t ch, uint8_t pgm)
{
    br_pc_req = (uint8_t)(pgm + 1u);
    br_pc_req_ch = ch;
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
 *   04 ESET   set, flags, total, first, n, (namelen, name...) x n
 *   05 VSET   set, flags, kind, dec, fmt, total, first, n,
 *             unitlen, unit..., value x n
 *
 * THE BYTE OFFSET, AND WHY IT IS IN HERE. A host's model of this instrument
 * is the patch image: DUMP returns it, LOAD takes it, and 45 CHANGE
 * reports movement as OFFSETS INTO IT.
 *
 * THE SIZE IS NOT WRITTEN HERE ANY MORE, and that is the point. This comment
 * said "the 687-byte patch image" for three format bumps after it stopped
 * being true (687 -> 699 -> 709 -> 719), and on 2026-12-10 a spec written
 * for the program-change work read it and budgeted RAM per slot from it. A
 * stale number in prose is not harmless: it is indistinguishable from a
 * current one to anybody who was not there. INFO reports sizeof(patch_t) and
 * is the only thing allowed to answer the question -- a host that hardcodes
 * the size gets BR_E_SIZE, which is exactly the service that check exists to
 * perform. A descriptor that named a control and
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
 *
 * --- THE ENUMERATION MEMBER LABELS, record type 04 -------------------------
 *
 * A VST3 publishes all 494 as discrete automation targets with `max + 1`
 * steps and has no way to name a step, so MODSRC, MODTGT, MODCRV, LFOMODE,
 * LFOPOL, ENTRIG, ONOFF, the filter modes, the FX types and the destinations
 * all showed as bare integers. A modulation matrix page full of integers is
 * unusable, and a `K_*` table mirrored into the plugin goes stale the moment
 * a kind gains a member -- a label that disagrees with the panel is worse
 * than no label. So the device says.
 *
 *   04 ESET   set, flags, total, first, n, (namelen, name...) x n
 *
 * and every 02 CTRL gains ONE APPENDED BYTE, after its name, naming the set
 * its values are drawn from (0 = none). Appended after the name is exactly
 * the case the length prefix was put there for: a host written before this
 * reads the name, reaches the record's LEN and skips the byte, unchanged.
 *
 * A SET IS EMITTED ONCE PER REPLY, NOT ONCE PER CONTROL, which is the whole
 * reason the reference byte exists. Thirty-two matrix slots share one MODSRC
 * list; twelve cables and four FX channels share one DEST list. Inlining the
 * members into each CTRL would have put the 13-name source list on the wire
 * thirty-two times and the 203-name target list thirty-two times -- about
 * 52 KB where the whole walk is 9 KB. Only the sets the reply's own controls
 * actually reference are sent, so `DESCRIBE FX 1` carries the FX type list
 * and the destination list and nothing else.
 *
 * CHUNKED, because a record's LEN is one byte. `first` is the member index
 * this record starts at and `total` is the set's whole size, so a host
 * reassembles without caring where the breaks fell. Braids' 48 shapes and
 * the matrix's 203 targets both need several.
 *
 * WHICH KINDS ARE ENUMERATIONS is dsp/engine/fm1_enum.h, MIT, shared with
 * dsp/tests/test_blocks.cc and -- this is the point -- with ui_fmt. The
 * panel's thirteen name-array lookups were moved into it, so the label on
 * this wire and the label on that screen are one lookup rather than two that
 * agree today. The rule is `max + 1` NAMED members, one per value: that
 * takes in ONOFF through MODTGT and deliberately leaves out K_ROOM,
 * K_FXPOLE, K_DMODE, K_BITS, K_SRATE and K_CURVE, which are 128-step
 * controls that happen to print a word. Handing a host 128 labels for a
 * reverb's DECAY would be a lie about what the control is.
 *
 * AND BEING HONEST WAS NOT THE SAME AS BEING USEFUL. That exclusion is
 * right and it left the reverb's ROOM reaching a host as a bare slider
 * reading `072` for a control the panel has always drawn as "HALL" -- so
 * the room was, in the owner's words, something "i cant select ... in the
 * plugin". Two of the six are now sent as BANDED sets: still 0..127, still
 * 128 automation steps, but carrying their member names AND the lowest
 * value that reaches each one, so a host can draw segments without being
 * told a lie about the control's shape. See BR_EF_BANDED and fm1_enum.h.
 *
 * The other four stay out, and for better reasons than "not yet": K_BITS,
 * K_SRATE and K_CURVE already publish real NUMBERS through the value sets
 * below, which beats a word; and K_DMODE is composed by ui_spread rather
 * than read from a table, so it has no members to publish.
 *
 * THE 203 COMPUTED TARGETS. MT_NTARGET is the biggest enumeration here and
 * the only one with no array behind it: fm1_modtgt_decode() owns the layout
 * and a name is COMPOSED -- "V2 F1CUT", "ALL PITCH", "FX3 DECAY". It is
 * enumerated anyway, all 203, through ui_modtgt -- the panel's own composer,
 * the same call the MATRIX page draws with. Publishing the recipe instead
 * (the category bases, the run widths, the suffix lists) was the alternative
 * and is the worse one: it makes the HOST reimplement a composer with five
 * special cases in it -- ALL's prefix, a voice slot's name taken from that
 * voice's loaded SLOT TYPE, the "-P16-" form for a slot the type does not
 * use, one-based slot numbering -- and every one of those is a fresh chance
 * for the plugin to spell a target differently from the panel. The rule in
 * this file is point at the instrument's names, and ui_modtgt is where they
 * are. It costs about 1.5 KB, once per reply, and only when the MD block is
 * in scope.
 *
 * AND IT IS A SNAPSHOT, FLAGGED AS ONE. 64 of those 203 name an FX slot and
 * follow the channel's loaded TYPE; 12 more name a voice's insert slot and
 * follow its SLOT TYPE. So the MODTGT set carries BR_EF_DYNAMIC, the same
 * contract BR_CF_DYNAMIC already states for the 64 FX slot records: re-read
 * the block when a TYPE moves -- which a subscribed host sees as a CHANGE
 * byte -- rather than trusting the cache. `DESCRIBE MD` is 128 records and
 * one set, not the whole walk.
 *
 * NO STATIC SET CAN BE A SNAPSHOT BY ACCIDENT, and test_blocks.cc asserts
 * it: not one of the kinds an FX slot resolves to through FM1_FX_PKIND is an
 * enumeration, so a label set and the dynamic contract cannot collide. The
 * day a slot's kind becomes one, that assertion fires.
 *
 * --- THE NUMERIC VALUES, record type 05 ------------------------------------
 *
 * The label sets answered "what is step 4 of SOURCE called". This is the
 * other half of the same complaint and the owner's own words for it: the
 * interface is 0..127 almost everywhere, and `072` is the knob reading its
 * own position back. The panel has always shown 1.2 kHz, 540 ms, 0.21 Hz,
 * -12 cents; a host could not, because the maps behind those are
 * `fm1_lfo_mhz[]`, `fm1_crush_hz[]`, `fm1_fx_delay_tab[]` and
 * `fm1_rv_rt60_cs()` -- tables in dsp/, which a plugin does not link and must
 * not copy. A mirrored table is exactly what this protocol exists to delete,
 * and a wrong number is worse than no number: "540 ms" that is really 118 ms
 * is a lie with a unit on it.
 *
 *   05 VSET   set, flags, kind, dec, fmt, total, first, n,
 *             unitlen, unit..., value x n
 *
 * and every 02 CTRL gains a SECOND appended byte, after the label-set one,
 * naming the value set its numbers come from (0 = none).
 *
 * NUMBERS, NOT STRINGS, and the test is whether the number is exact. It is:
 * each value is a scaled integer in a canonical unit, and `dec` says how
 * scaled -- `shown = value / 10^dec` followed by `unit`. K_HZ ships
 * milli-hertz with dec 3, so 1,046,500 is 1046.500 Hz and whether the host
 * draws that "1.0 kHz" or "1046 Hz" is a printf choice rather than data.
 * 128 integers is fewer bytes than 128 four-character strings AND more use:
 * a number can be drawn as a curve, compared, and automated.
 *
 * `fmt` is the field width in bytes in its low nibble and bit 7 set when the
 * values are signed; values follow little-endian, two's complement. The width
 * is SCANNED off the real table by `fm1_quant_width` rather than declared, so
 * a regenerated sweep widens its own field instead of truncating into a
 * plausible wrong number.
 *
 * ONE SET PER KIND, NOT PER CONTROL, for the reason the label sets are:
 * sixty-two controls are K_PCT and eleven are K_HZ. Chunked on `first` /
 * `total` the same way, because a record's LEN is one byte and 128 values of
 * four bytes is not.
 *
 * THE DEVICE'S OWN ARITHMETIC, not a formula the host re-derives, including
 * where the formula looks trivial: K_PCT is `v * 100 / 127` TRUNCATED, which
 * is 0, 0, 1, 2 ... and not the rounded sweep a host would naturally write.
 *
 * FOURTEEN SETS AND ONE RULE FOR THE FRACTION. Six of the kinds carry a Q8
 * fine layer, and for those the reading between two published entries is a
 * straight linear interpolation -- `FM1_QF_INTERP`, flagged on the set, and
 * it is the SAME interpolation the panel runs, in the same unit, which is why
 * the canonical units are micro-milliseconds and milli-hertz rather than the
 * obvious ones. See dsp/engine/fm1_quant.h.
 *
 * AND ONE OF THE FOURTEEN IS A SNAPSHOT. The reverb's DECAY is a time only
 * once you know the ROOM -- the four rooms' loops differ by 2.7x and their
 * RT60s by sixteen, so the same knob is 17.8 s in ROOM and 54.9 in HALL. So
 * K_RVSEC is one set PER FX CHANNEL, computed from that channel's own ROOM
 * knob, and it carries `BR_VF_DYNAMIC`: the same contract `BR_EF_DYNAMIC` and
 * `BR_CF_DYNAMIC` already state. Re-read `DESCRIBE FX <channel>` when ROOM or
 * TYPE moves -- which a subscribed host already sees as a CHANGE byte --
 * rather than trusting the cache. Nothing else here depends on the patch, and
 * test_blocks.cc asserts that: exactly one kind carries the flag.
 *
 * WHICH SETS A REPLY CARRIES still follows from what its controls resolve to,
 * so a reply with no CRUSH loaded does not ship the crusher's rate table.
 */
#define BR_D_BLOCK   0x01u
#define BR_D_CTRL    0x02u
#define BR_D_FIELD   0x03u
#define BR_D_ESET    0x04u
#define BR_D_VSET    0x05u

#define BR_CF_DYNAMIC 0x01u     /* the name and kind follow the loaded TYPE */
#define BR_CF_INERT   0x02u     /* ... and this type does not use the slot */

#define BR_EF_DYNAMIC 0x01u     /* the member names follow the loaded TYPEs */
/* BANDED: the control is still 0..127 and its members are RANGES of it
 * rather than values of it. Every member record carries one extra LEADING
 * byte -- the lowest control value that selects it -- before its length and
 * its name. dsp/engine/fm1_enum.h's banded section says which kinds and why
 * this is not simply an enumeration.
 *
 * A FLAG AND NOT A SILENT CHANGE OF SHAPE, because a host that did not know
 * would read that value byte as a name length and produce garbage. An old
 * host sees an unknown flag on a set it never asked for; every set it
 * already understood is unchanged to the byte. */
#define BR_EF_BANDED  0x02u

/* CONTINUOUS: the set has ONE MEMBER PER CONTROL VALUE -- member i is the
 * label for value i, all 128 of them -- and a host must draw a KNOB with
 * the member as its readout, NOT a list.
 *
 * The delay's SPREAD is the case and the reason. It is a fraction composed
 * per value by fm1_fx_dly_spread_str, not a word looked up in a table, so
 * fm1_enum.h deliberately does not serve it: "a 128-position fraction is
 * still not an enumeration a host should turn into a dropdown". Without
 * members the plugin could only draw a bare 0..127 while the panel beside
 * it read `3/4`.
 *
 * A FLAG RATHER THAN A SET THAT MERELY HAPPENS TO HAVE 128 MEMBERS, because
 * the two call for different widgets and nothing else on the wire says
 * which. The record layout is the plain one -- no leading value byte, since
 * the member index IS the control value -- so a host that ignores the flag
 * degrades to a 128-item list rather than to garbage, which is the weaker
 * half of what BR_EF_BANDED promises but is the honest outcome here. */
#define BR_EF_CONT    0x04u

/* The value set's flags ARE fm1_quant.h's, passed through unchanged rather
 * than translated into a second vocabulary: FM1_QF_DYNAMIC is bit 0 and
 * FM1_QF_INTERP bit 1, which is what BR_EF_DYNAMIC already is. FM1_QF_SIGNED
 * is deliberately NOT here -- it belongs with the field width, in `fmt`,
 * because that is the question it answers. */
#define BR_VF_DYNAMIC FM1_QF_DYNAMIC
#define BR_VF_INTERP  FM1_QF_INTERP
#define BR_VF_MASK    (BR_VF_DYNAMIC | BR_VF_INTERP)

#define BR_NAME_MAX  16u
/* The most value bytes one VSET record carries, chosen to match the ESET
 * record's own member budget so neither can be the thing that overflows a
 * LEN byte: 112 + a ten-byte header + a unit is comfortably inside 255. */
#define BR_VAL_MAX   112u

/* THE LABEL SET IDS.
 *
 * Deliberately NOT a wire constant, and that is a decision rather than an
 * omission. A declared, append-only enum is what the BLOCK ids are, because
 * a host stores a block id in a project file for years. A set id is stored
 * by nobody: it is meaningful only inside a reply, beside the descriptor
 * REVISION the same INFO carries, and a host that finds the revision moved
 * has thrown its cached profile away before it could misread one. So these
 * are opaque to a host and free to be renumbered here, which deletes the
 * "never renumber" rule from a list that would otherwise have to grow a
 * member every time a kind did.
 *
 * The EQ is three ids rather than one: the three bands run different mode
 * lists -- SHELF/HIGHPASS, PEAK/NOTCH, SHELF/LOWPASS -- which is what keeps
 * the whole EQ to one bit per band instead of a type menu, and a set per
 * band is how that reaches a host at all. */
enum {
    BR_ES_NONE = 0,
    BR_ES_ONOFF, BR_ES_SHAPE, BR_ES_FTYPE, BR_ES_FXTYPE, BR_ES_DEST,
    BR_ES_LFOMODE, BR_ES_MODSRC, BR_ES_SLOT, BR_ES_POLES, BR_ES_ENVMODE,
    BR_ES_ENTRIG, BR_ES_LFOPOL, BR_ES_MODCRV, BR_ES_MODTGT,
    /* BANDED, not enumerations -- see BR_EF_BANDED. They sit in the same id
     * space because they travel in the same record; what makes them
     * different is the flag, not the numbering. */
    BR_ES_ROOM, BR_ES_FXPOLE, BR_ES_SYNC, BR_ES_SYDIV,
    BR_ES_SPREAD,                       /* continuous -- see BR_EF_CONT */
    BR_ES_MIDICH, BR_ES_VMODE,
    BR_ES_EQMODE,                       /* + the band: one list each */
    BR_ES_N = BR_ES_EQMODE + EQ_BANDS
};

/* Which sets a reply references is collected in one word before anything is
 * emitted, so a set is sent once however many controls point at it. 32 is
 * plenty and is checked rather than assumed. */
typedef char br_eset_ids_fit_a_word[BR_ES_N <= 32 ? 1 : -1];

/* THE VALUE SET IDS, opaque to a host for exactly the reason the label set
 * ids are: a set id is meaningful only inside a reply, beside the descriptor
 * REVISION the same INFO carries, and nobody stores one.
 *
 * TWO MILLISECOND SETS, because HOLD is not timed like ATTACK, DECAY and
 * RELEASE: those settle exponentially over about 4.6 time constants, HOLD is
 * a sample counter one time constant long, and they differ by that factor.
 * One table each.
 *
 * AND ONE DECAY SET PER FX CHANNEL, because a reverb's decay in seconds
 * needs the channel's own ROOM. That is the only one of the fourteen that
 * reads anything but its own knob. */
enum {
    BR_VS_NONE = 0,
    BR_VS_PCT, BR_VS_BIP, BR_VS_CENTS, BR_VS_OCT, BR_VS_HZ,
    BR_VS_MS, BR_VS_HOLD, BR_VS_RATE, BR_VS_SRATE, BR_VS_BITS,
    BR_VS_DMS, BR_VS_RVMS, BR_VS_CURVE, BR_VS_SLEW,
    BR_VS_RVSEC,                        /* + the channel: one table each */
    BR_VS_N = BR_VS_RVSEC + FM1_FX_CHANS
};

typedef char br_vset_ids_fit_a_word[BR_VS_N <= 32 ? 1 : -1];

static uint32_t br_dn;          /* descriptor bytes pending in br_body + 2 */
static uint8_t  br_dseq;
static uint32_t br_dcrc;
static uint8_t  br_dgone;       /* the host stopped draining: give up */
/* DIGEST MODE. The same emitters, with the frame buffer swapped for a CRC:
 * br_desc_put feeds br_dcrc and nothing reaches the wire. This is what makes
 * the revision INFO reports a property of the walk rather than a constant
 * somebody has to remember to bump -- see br_desc_rev. */
static uint8_t  br_digging;

static void br_desc_flush(void)
{
    if (br_digging) { br_dn = 0; return; }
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
    /* Digesting: the records never touch br_body, so a revision can be taken
     * while a reply is not in flight and costs no buffer. */
    if (br_digging) { br_dcrc = ota_crc16(p, n, br_dcrc); return; }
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

/* --- the label sets -------------------------------------------------------
 *
 * WHICH SET A KIND DRAWS FROM. The mapping from a display kind to a set id,
 * and nothing else: what the members are CALLED is fm1_enum.h's answer and
 * the panel's, asked below.
 *
 * `band` is read only by K_EQMODE. Every other kind ignores it, which is why
 * one function covers both the voice blocks and the global ones. */
static uint8_t br_eset_of(uint8_t kind, uint8_t band)
{
    switch (kind) {
    case K_ONOFF:   return BR_ES_ONOFF;
    case K_SHAPE:   return BR_ES_SHAPE;
    case K_FTYPE:   return BR_ES_FTYPE;
    case K_FXTYPE:  return BR_ES_FXTYPE;
    case K_DEST:    return BR_ES_DEST;
    case K_LFOMODE: return BR_ES_LFOMODE;
    case K_MODSRC:  return BR_ES_MODSRC;
    case K_SLOT:    return BR_ES_SLOT;
    case K_POLES:   return BR_ES_POLES;
    case K_ENVMODE: return BR_ES_ENVMODE;
    case K_ENTRIG:  return BR_ES_ENTRIG;
    case K_LFOPOL:  return BR_ES_LFOPOL;
    case K_MODCRV:  return BR_ES_MODCRV;
    case K_MODTGT:  return BR_ES_MODTGT;
    case K_ROOM:    return BR_ES_ROOM;      /* banded */
    case K_FXPOLE:  return BR_ES_FXPOLE;    /* banded */
    /* BANDED TOO, and its absence here is why an LFO's SYNC reached a host
     * as a bare 127 while its MODE arrived as "SINE". br_desc_eset and
     * br_eset_member are both generic -- they ask fm1_band_count(kind) and
     * would have published the subdivisions unchanged -- but a kind with no
     * id in THIS switch falls to BR_ES_NONE and never reaches either of
     * them. Adding a kind to fm1_enum.h is therefore only half of making it
     * speakable; this is the other half. */
    case K_SYNC:    return BR_ES_SYNC;      /* banded */
    case K_SYDIV:   return BR_ES_SYDIV;     /* banded */
    case K_DMODE:   return BR_ES_SPREAD;    /* continuous */
    case K_MIDICH:  return BR_ES_MIDICH;
    case K_VMODE:   return BR_ES_VMODE;
    case K_EQMODE:  return (uint8_t)(BR_ES_EQMODE + band % (uint8_t)EQ_BANDS);
    default:        return BR_ES_NONE;
    }
}

/* Is this kind's set a run of RANGES rather than a run of values?
 *
 * Asked of the KIND and answered by the engine, so this file never carries a
 * second list of which kinds are banded. */
static uint8_t br_kind_banded(uint8_t kind)
{
    return (uint8_t)(fm1_band_count(kind) != 0u);
}

/* Is this kind's label COMPOSED per value rather than looked up?
 *
 * Not asked of the engine the way br_kind_banded is, and it cannot be:
 * fm1_enum.h has no answer for SPREAD on purpose, because answering would
 * mean handing out a pointer to a shared buffer. So the list lives here,
 * beside br_eset_of's -- which is already the one place that maps a kind to
 * what a host should be shown -- rather than becoming a second opinion in a
 * header that has declined to have one. */
static uint8_t br_kind_cont(uint8_t kind)
{
    return (uint8_t)(kind == K_DMODE);
}

/* MEMBER `v` OF SET `s`, SPELLED THE WAY THE PANEL SPELLS IT.
 *
 * Two sources and no third: fm1_enum.h for a kind backed by one of the
 * engine's name arrays, and ui_modtgt for the one that is composed. Both are
 * what the screen draws from, so a label here cannot disagree with a label
 * there. `out` must hold BR_NAME_MAX + 1.
 *
 * THE KIND IS PASSED IN rather than looked back up from the set id. There is
 * no inverse table in this file on purpose: an inverse is a second statement
 * of br_eset_of's mapping and would be free to disagree with it. The walk
 * records which kind produced each set as it collects them, so the reverse
 * direction is OBSERVED rather than restated. The band is the one thing the
 * id does carry, because BR_ES_EQMODE is a run of them. */
static const char *br_eset_member(uint8_t s, uint8_t kind, uint8_t v, char *out)
{
    uint8_t band = (uint8_t)(s >= BR_ES_EQMODE && s < BR_ES_N
                             ? s - BR_ES_EQMODE : 0);
    const char *nm;

    if (kind == K_MODTGT) {
        /* The composer the MATRIX page uses. It reaches into the live patch
         * -- the channel's TYPE, the voice's SLOT TYPE -- which is exactly
         * why this set is flagged BR_EF_DYNAMIC. */
        ui_modtgt(v, out);
        return out;
    }
    /* A banded set's `v` is a BAND INDEX, not a control value -- which is
     * the whole difference between the two and the reason the flag exists.
     * Same single source as every other name: the panel's own table. */
    if (br_kind_banded(kind)) {
        nm = fm1_band_name(kind, v);
        return nm ? nm : "?";
    }
    /* SPELLED FROM THE ONE FORMATTER, into the caller's buffer. fm1_route.h
     * owns the arithmetic; the panel does exactly this into a buffer of its
     * own. FM1_SPF_STRMAX is 8 and BR_NAME_MAX is 16, so it cannot overrun
     * -- the widest it produces is "~15/16", six. */
    if (br_kind_cont(kind)) {
        fm1_fx_dly_spread_str(v, out);
        return out;
    }
    nm = fm1_enum_name(kind, band, v);
    return nm ? nm : "?";
}

static void br_desc_eset(uint8_t s, uint8_t kind)
{
    uint8_t  banded = br_kind_banded(kind);
    uint8_t  cont   = br_kind_cont(kind);
    /* 128 BY DEFINITION, not by a table: one member per control value is
     * what BR_EF_CONT means. */
    uint16_t total = cont   ? 128u
                   : banded ? fm1_band_count(kind)
                            : fm1_enum_count(kind);
    uint16_t first = 0;
    uint8_t  flags = banded ? BR_EF_BANDED : cont ? BR_EF_CONT : 0u;

    if (!total) return;
    /* THE COMPOSED SET IS A SNAPSHOT. 64 of its 203 members name an FX slot
     * and follow that channel's loaded TYPE; 12 more name a voice's insert
     * slot. Same contract as BR_CF_DYNAMIC on the 64 FX control records:
     * re-read the block when a TYPE moves. */
    if (kind == K_MODTGT) flags = BR_EF_DYNAMIC;
    /* A BANDED SET IS NOT A SNAPSHOT. Its names and its breakpoints come
     * from compile-time tables and the engine's own 0..127 mapping; neither
     * reads the patch. So it never carries BR_EF_DYNAMIC, it is safe in the
     * digest with its members, and a host may cache it for the life of a
     * descriptor revision -- unlike the composed target list above. */

    /* THE DIGEST TAKES THE HEADER AND NOT THE MEMBERS of a dynamic set, for
     * the same reason br_ctrl_kind skips the live FX lookups when digesting:
     * the revision has to be a property of the firmware and not of the
     * patch, or it would move every time somebody changed an effect and a
     * host would throw away a cache that was perfectly good. Growing the
     * target map still moves it -- `total` is in the digest.
     *
     * OF A DYNAMIC SET, AND THE TEST HAS TO SAY SO. This read `br_digging &&
     * flags`, which is every flagged set -- and BR_EF_BANDED is a flag. So a
     * banded set's member NAMES never entered the digest, and renaming one
     * (FM1_RVROOM_NAME, FM1_FPOLE_NAME, FM1_SY_NAME) changed the firmware
     * without moving the revision: a host would keep showing the old word
     * out of a cache it had no reason to doubt. `total` was in the digest,
     * so adding or removing a band was caught; only renames were invisible.
     *
     * The comment directly above already said banded sets are "safe in the
     * digest with its members", and br_desc_vset 120 lines down already
     * tests `flags & BR_VF_DYNAMIC` rather than bare `flags`. The ESET path
     * was the odd one out. Bug family 14: a cached value whose source could
     * change. */
    if (br_digging && (flags & BR_EF_DYNAMIC)) {
        uint8_t h[5];
        h[0] = BR_D_ESET; h[1] = 3u; h[2] = s; h[3] = flags;
        h[4] = (uint8_t)total;
        br_desc_put(h, 5u);
        return;
    }

    while (first < total) {
        /* One record, as many members as fit. The LEN byte caps a record at
         * 255 and this stops well short of it, so the header's arithmetic
         * cannot be the thing that overflows. */
        uint8_t r[8u + 112u + BR_NAME_MAX];
        /* ui_modtgt composes into this and has no bound of its own; the
         * longest it can make is "V1 S1FEEDBK", eleven. Room to spare. */
        char nb[BR_NAME_MAX + 9u];
        uint32_t w = 2;
        uint16_t n = 0;

        r[w++] = s;
        r[w++] = flags;
        r[w++] = (uint8_t)total;
        r[w++] = (uint8_t)first;
        w++;                            /* n, filled in below */

        while (first + n < total) {
            const char *nm = br_eset_member(s, kind, (uint8_t)(first + n), nb);
            uint32_t k = 0;
            while (nm[k] && k < BR_NAME_MAX) k++;
            /* The band's leading value byte counts against the budget the
             * same way the name's length byte does. Getting this wrong
             * would overflow the record rather than split it. */
            if (w + (banded ? 2u : 1u) + k > 2u + 112u) break;
            /* THE LOWEST CONTROL VALUE THAT REACHES THIS BAND, scanned off
             * the engine's mapping by fm1_band_first rather than computed
             * here -- see fm1_enum.h. It is what a host writes when the
             * player picks this member, and what it compares against to
             * decide which member the current value is in. */
            if (banded) r[w++] = fm1_band_first(kind, (uint8_t)(first + n));
            w = br_desc_name(r, w, nm);
            n++;
        }
        r[6] = (uint8_t)n;
        r[0] = BR_D_ESET;
        r[1] = (uint8_t)(w - 2u);
        br_desc_put(r, w);
        first = (uint16_t)(first + n);
        if (!n) break;                  /* a name longer than the record: stop
                                         * rather than spin, which cannot
                                         * happen while BR_NAME_MAX is 16 */
    }
}

/* A MEMBER INDEX IS A BYTE, here and in a patch and on a CC, and `total`
 * and `first` above are bytes with it. The biggest enumeration is the matrix
 * target map, at 203; the day it passes 255 those two fields have to widen
 * before it ships, because a `total` of 256 writes as 0 and a host would
 * read an empty set rather than a broken one. Checked rather than hoped,
 * since the map has already gone 60 -> 112 -> 140 -> 203. The last of
 * those added the modulators as destinations and left 53 of headroom. */
typedef char br_eset_members_fit_a_byte[MT_NTARGET <= 255 ? 1 : -1];

/* --- the value sets -------------------------------------------------------
 *
 * WHICH SET A CONTROL'S NUMBERS COME FROM, and the CONTEXT that set is
 * computed in. The mapping, and nothing else: what the numbers ARE is
 * fm1_quant.h's answer and the panel's, asked below.
 *
 * `ctx` is three different things and each is named where it is read:
 * the centre for the two centred kinds, which half of the envelope table for
 * K_MS, and the ROOM for the reverb's decay. Every other kind ignores it.
 *
 * THE FX CHANNEL'S ROOM IS READ LIVE, the same ui_fx_room the FX page and the
 * matrix target already use, so a decay published here and a decay drawn on
 * the panel cannot disagree about which room is loaded. While DIGESTING it
 * reads 0 instead: the revision must be a property of the firmware and not of
 * where somebody left a knob, and a dynamic set contributes only its header
 * to the digest anyway. */
static uint8_t br_vset_of(uint8_t blk, uint8_t inst, uint8_t kind,
                          uint16_t idx, const fm1_pdef_t *d, uint8_t *ctx)
{
    *ctx = 0;
    switch (kind) {
    case K_PCT:   return BR_VS_PCT;
    case K_BIP:   return BR_VS_BIP;
    case K_CENTS: *ctx = d->def; return BR_VS_CENTS;
    case K_OCT:   *ctx = d->def; return BR_VS_OCT;
    case K_HZ:    return BR_VS_HZ;
    case K_MS:
        *ctx = fm1_quant_ms_ctx(FM1_BLOCK_IS_VOICE(blk), idx);
        return (uint8_t)(*ctx ? BR_VS_HOLD : BR_VS_MS);
    case K_RATE:  return BR_VS_RATE;
    case K_SRATE: return BR_VS_SRATE;
    case K_BITS:  return BR_VS_BITS;
    case K_DMS:   return BR_VS_DMS;
    case K_RVMS:  return BR_VS_RVMS;
    case K_CURVE: return BR_VS_CURVE;
    case K_SLEW:  return BR_VS_SLEW;
    case K_RVSEC:
        *ctx = br_digging ? 0u : fm1_fx_room(ui_fx_room(inst));
        return (uint8_t)(BR_VS_RVSEC + (inst % (uint8_t)FM1_FX_CHANS));
    default:      return BR_VS_NONE;
    }
}

static void br_desc_vset(uint8_t s, uint8_t kind, uint8_t ctx, uint8_t max)
{
    fm1_quant_t q;
    uint16_t total = (uint16_t)max + 1u;
    uint16_t first = 0;
    uint8_t  flags, width, fmt;

    if (!fm1_quant_of(kind, &q)) return;
    flags = (uint8_t)(q.flags & BR_VF_MASK);
    width = fm1_quant_width(kind, ctx, max);
    fmt   = (uint8_t)(width | ((q.flags & FM1_QF_SIGNED) ? 0x80u : 0u));

    /* THE DIGEST TAKES THE HEADER AND NOT THE VALUES of a dynamic set, for
     * the same reason br_desc_eset skips a dynamic set's member names: the
     * revision has to be a property of the firmware, not of which room the
     * reverb happens to be in, or a host would throw away a cache that was
     * perfectly good every time somebody turned a knob. The unit, the scale
     * and the count are still in it, so a set that changes shape still moves
     * the revision. */
    if (br_digging && (flags & BR_VF_DYNAMIC)) {
        uint8_t h[6u + BR_NAME_MAX];
        uint32_t w = 2;
        h[w++] = s;
        h[w++] = flags;
        h[w++] = kind;
        h[w++] = q.dec;
        h[w++] = (uint8_t)total;
        w = br_desc_name(h, w, q.unit);
        h[0] = BR_D_VSET;
        h[1] = (uint8_t)(w - 2u);
        br_desc_put(h, w);
        return;
    }

    while (first < total) {
        /* One record, as many values as fit. */
        uint8_t r[12u + BR_VAL_MAX + BR_NAME_MAX];
        uint32_t w = 2, nslot;
        uint16_t n = 0;

        r[w++] = s;
        r[w++] = flags;
        r[w++] = kind;
        r[w++] = q.dec;
        r[w++] = fmt;
        r[w++] = (uint8_t)total;
        r[w++] = (uint8_t)first;
        nslot = w++;                    /* n, filled in below */
        /* THE UNIT RIDES EVERY CHUNK, as `total` and `flags` already do, so
         * a record is readable on its own and a host that joins the pieces
         * by `first` needs no state between them. Three bytes a chunk. */
        w = br_desc_name(r, w, q.unit);

        while (first + n < total && (uint32_t)(n + 1) * width <= BR_VAL_MAX) {
            uint32_t u = (uint32_t)fm1_quant_at(kind, ctx,
                                                (uint8_t)(first + n));
            uint8_t k;
            for (k = 0; k < width; k++)
                r[w++] = (uint8_t)(u >> (8u * k));
            n++;
        }
        r[nslot] = (uint8_t)n;
        r[0] = BR_D_VSET;
        r[1] = (uint8_t)(w - 2u);
        br_desc_put(r, w);
        first = (uint16_t)(first + n);
        if (!n) break;                  /* a width past the record, which
                                         * cannot happen while BR_VAL_MAX is
                                         * 112 and the widest field is 4 */
    }
}

/* A RECORD'S LEN IS ONE BYTE, and this record is the longest kind the stream
 * carries: ten fixed bytes, a unit, and BR_VAL_MAX of values. Raising either
 * budget past 255 together would write a length that wraps, and a host would
 * parse the rest of the walk out of step rather than fail -- so the two are
 * checked against the field rather than eyeballed.
 *
 * `total` and `first` are bytes as well, as they are in an ESET. A value set
 * is indexed by a parameter's 0..max and the widest control on the instrument
 * is 127, so the 255 ceiling is distant; the day a max reaches it, those two
 * fields have to widen before it ships, because a `total` of 256 writes as 0
 * and a host would read an empty set rather than a broken one. */
typedef char br_vset_record_fits_a_len
    [8u + 1u + BR_NAME_MAX + BR_VAL_MAX <= 255u ? 1 : -1];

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

/* THE KIND A CONTROL IS ACTUALLY SHOWN AS, and the flags that go with it.
 *
 * Split out of br_desc_ctrl because the set-collecting pass needs the same
 * answer the emitting pass does, and resolving it twice in two places is how
 * a control ends up referencing a set it was never sent. */
static uint8_t br_ctrl_kind(uint8_t id, uint8_t inst, uint8_t ctl,
                            const fm1_pdef_t *d, uint8_t *cf, const char **nm)
{
    uint8_t kind = d->kind;

    *cf = 0;
    *nm = d->name;

    /* The one place a name is not simply the table's. ui_fx_type and
     * ui_fx_room are the SAME two reads the FX page and the matrix target
     * use, so a descriptor and the screen cannot disagree about what is
     * loaded in a channel. */
    if (id == FM1_B_FX && ctl >= G_FX_P1) {
        /* DYNAMIC IS A PROPERTY OF THE POSITION, not of what is loaded --
         * which matters because the digest below takes this branch with the
         * live lookups skipped. A slot that stopped being dynamic has to
         * move the revision; a knob turn must not. */
        *cf = BR_CF_DYNAMIC;
        if (!br_digging) {
            uint8_t t = ui_fx_type(inst), slot = (uint8_t)(ctl - G_FX_P1);
            *nm = fm1_fx_pname(t, slot, ui_fx_room(inst));
            /* _display_kind, not the raw table: a synced delay's TIME
             * selects a note value rather than a duration, and a host
             * drawing it as 0..186 ms would be inventing a number the
             * device does not have. The rule is in fm1_route.h, beside the
             * kind table it overrides and beside the smoothing rule that
             * is its twin.
             *
             * SAFE UNDER THE DIGEST because the whole branch is inside
             * `if (!br_digging)`. The revision must be a property of the
             * firmware and not of the patch -- turning SYNC on changes what
             * a host should draw, and it already learns that from the
             * CHANGE byte and BR_CF_DYNAMIC, which this slot has carried
             * since FX slots became type-dependent. */
            kind = fm1_fx_slot_display_kind(
                t, slot, fm1_fx_sync_on(ui_fx_sync(inst)));
            if ((*nm)[0] == '-') *cf |= BR_CF_INERT;
        }
    }
    return kind;
}

/* AND THE LABEL SET IT DRAWS FROM, 0 for a control that is not an
 * enumeration. The band is the EQ's, and only K_EQMODE reads it. */
static uint8_t br_ctrl_eset(uint8_t id, uint8_t inst, uint8_t ctl)
{
    const fm1_block_t *b = &FM1_BLOCK[id];
    const fm1_pdef_t *d;
    const char *nm;
    uint8_t voice, cf, sub;
    uint16_t idx;

    if (!fm1_block_addr(id, inst, ctl, &voice, &idx)) return BR_ES_NONE;
    d = FM1_BLOCK_IS_VOICE(id) ? &FM1_PDEF[idx] : &FM1_GDEF[idx];
    sub = (uint8_t)(FM1_BLOCK_IS_VOICE(id) && b->per ? inst % b->per : inst);
    return br_eset_of(br_ctrl_kind(id, inst, ctl, d, &cf, &nm), sub);
}

/* AND THE VALUE SET ITS NUMBERS COME FROM, 0 for a control with no canonical
 * quantity -- a plain step count, or an enumeration, which has a label set
 * instead. Resolved through the same br_ctrl_kind the record's own `kind`
 * byte comes from, so an FX slot's table follows its loaded TYPE exactly as
 * its name and kind do. That makes this byte part of the BR_CF_DYNAMIC
 * snapshot, which is why it sits on the record beside them. */
static uint8_t br_ctrl_vset(uint8_t id, uint8_t inst, uint8_t ctl)
{
    const fm1_pdef_t *d;
    const char *nm;
    uint8_t voice, cf, ctx;
    uint16_t idx;

    if (!fm1_block_addr(id, inst, ctl, &voice, &idx)) return BR_VS_NONE;
    d = FM1_BLOCK_IS_VOICE(id) ? &FM1_PDEF[idx] : &FM1_GDEF[idx];
    return br_vset_of(id, inst, br_ctrl_kind(id, inst, ctl, d, &cf, &nm),
                      idx, d, &ctx);
}

static void br_desc_ctrl(uint8_t id, uint8_t inst, uint8_t ctl)
{
    const fm1_pdef_t *d;
    const char *nm;
    uint8_t r[16u + BR_NAME_MAX];
    uint8_t voice, kind, cf;
    uint16_t idx;
    uint32_t w = 2, off;

    if (!fm1_block_addr(id, inst, ctl, &voice, &idx)) return;
    if (FM1_BLOCK_IS_VOICE(id))
        off = BR_OFF_OF(br_stage.p[0][0]) + (uint32_t)voice * FD_NPARAM + idx;
    else
        off = BR_OFF_OF(br_stage.g[0]) + idx;
    d = FM1_BLOCK_IS_VOICE(id) ? &FM1_PDEF[idx] : &FM1_GDEF[idx];
    kind = br_ctrl_kind(id, inst, ctl, d, &cf, &nm);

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
    /* APPENDED AFTER THE NAME, which is the case the length prefix exists
     * for: a host written before label sets reads the name, hits the
     * record's LEN and skips this byte without knowing it was there. */
    r[w++] = br_ctrl_eset(id, inst, ctl);
    /* And one more, the same way: the VALUE set. A host written before this
     * reads the name and the label-set byte, reaches LEN and stops. */
    r[w++] = br_ctrl_vset(id, inst, ctl);
    r[0] = BR_D_CTRL;
    r[1] = (uint8_t)(w - 2u);
    br_desc_put(r, w);
}

/* THE WALK, over a scope: the patch layout, then the label sets the scope
 * references, then the blocks and their controls.
 *
 * TWO PASSES OVER THE CONTROLS, and the first one costs almost nothing: it
 * resolves each control's set and marks a bit, so a set is sent once rather
 * than once per control that uses it. Thirty-two matrix slots share one
 * 13-name SOURCE list and one 203-name TARGET list; inlining them would have
 * put ~52 KB on a wire whose whole walk is 9. The pass has to come first
 * because a host should have a set before the control that names it, and
 * because the alternative -- emitting a set the first time a control wants
 * it -- interleaves two record streams for no gain.
 *
 * Only the sets this scope references, so `DESCRIBE FX 1` carries the FX
 * type list and the destination list and nothing else. */
static void br_desc_walk(uint32_t blk0, uint32_t blk1,
                         uint32_t i0, uint32_t i1)
{
    uint32_t blk, sets = 0, vsets = 0, s;
    uint8_t  skind[BR_ES_N];        /* which kind produced each marked set */
    uint8_t  vkind[BR_VS_N], vctx[BR_VS_N], vmax[BR_VS_N];
    for (s = 0; s < (uint32_t)BR_ES_N; s++) skind[s] = 0;
    for (s = 0; s < (uint32_t)BR_VS_N; s++) vkind[s] = vctx[s] = vmax[s] = 0;

    for (blk = blk0; blk < blk1; blk++) {
        const fm1_block_t *bd = &FM1_BLOCK[blk];
        uint32_t hi = i1 < bd->ninst ? i1 : bd->ninst;
        uint32_t inst, ctl;
        for (inst = i0; inst < hi; inst++)
            for (ctl = 0; ctl < bd->nctl; ctl++) {
                uint8_t voice, cf, e, k, sub, vs, vc;
                uint16_t idx;
                const fm1_pdef_t *d;
                const char *nm;
                if (!fm1_block_addr((uint8_t)blk, (uint8_t)inst,
                                    (uint8_t)ctl, &voice, &idx)) continue;
                d = FM1_BLOCK_IS_VOICE(blk) ? &FM1_PDEF[idx] : &FM1_GDEF[idx];
                k = br_ctrl_kind((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl,
                                 d, &cf, &nm);
                sub = (uint8_t)(FM1_BLOCK_IS_VOICE(blk) && bd->per
                                ? inst % bd->per : inst);
                e = br_eset_of(k, sub);
                if (e) { sets |= 1u << e; skind[e] = k; }
                vs = br_vset_of((uint8_t)blk, (uint8_t)inst, k, idx, d, &vc);
                if (vs) {
                    vsets |= 1u << vs;
                    vkind[vs] = k; vctx[vs] = vc; vmax[vs] = d->max;
                }
                /* DIGESTING, the FX slots resolve to their DECLARED K_NUM
                 * above (br_ctrl_kind skips the live lookup so a knob turn
                 * cannot move the revision), which would leave the crusher's
                 * rate table, the delay's time table and the reverb's
                 * pre-delay out of the digest entirely -- a host would cache
                 * them and never be told they had changed. Marked from
                 * FM1_FX_PKIND instead: every kind the slot could resolve to,
                 * which depends on the firmware and not on the patch. */
                if (br_digging && blk == (uint32_t)FM1_B_FX
                    && ctl >= (uint32_t)G_FX_P1) {
                    uint8_t t;
                    for (t = 0; t < (uint8_t)FX_NTYPES; t++) {
                        uint8_t fk = FM1_FX_PKIND[t][ctl - G_FX_P1];
                        vs = br_vset_of((uint8_t)blk, (uint8_t)inst, fk,
                                        idx, d, &vc);
                        if (vs) {
                            vsets |= 1u << vs;
                            vkind[vs] = fk; vctx[vs] = vc; vmax[vs] = d->max;
                        }
                    }
                }
            }
    }

    /* The image's own shape first, every time. 72 bytes, and it is what lets
     * a host turn a CHANGE offset back into a control -- or find the parts
     * no triple names at all. */
    br_desc_layout();

    for (s = 1; s < (uint32_t)BR_ES_N && !br_dgone; s++)
        if (sets & (1u << s)) br_desc_eset((uint8_t)s, skind[s]);

    for (s = 1; s < (uint32_t)BR_VS_N && !br_dgone; s++)
        if (vsets & (1u << s))
            br_desc_vset((uint8_t)s, vkind[s], vctx[s], vmax[s]);

    for (blk = blk0; blk < blk1 && !br_dgone; blk++) {
        const fm1_block_t *bd = &FM1_BLOCK[blk];
        uint32_t hi = i1 < bd->ninst ? i1 : bd->ninst;
        uint32_t inst, ctl;
        br_desc_block((uint8_t)blk);
        for (inst = i0; inst < hi && !br_dgone; inst++)
            for (ctl = 0; ctl < bd->nctl; ctl++)
                br_desc_ctrl((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl);
    }
}

/* --- THE DESCRIPTOR SET'S REVISION ----------------------------------------
 *
 * A plugin caches the whole walk to disk and could not tell whether the cache
 * still describes the firmware in front of it. INFO's counts cannot answer:
 * a renamed control, a moved default, a kind that became an enumeration or a
 * parameter swapped for another in the same slot change none of NPARAM,
 * NGPARAM or sizeof(patch_t), and every one of them makes a cached profile
 * wrong in a way that shows up as the wrong knob moving.
 *
 * SO IT IS A DIGEST OF THE WALK, NOT A NUMBER TO BUMP. br_digging swaps
 * br_desc_put's frame buffer for the CRC and runs the real emitters over the
 * whole instrument, so the revision is a function of every byte a host could
 * cache: the six field records, each block's id/flags/per/counts/name, each
 * control's triple, max, default, kind, flags, offset, name and both set
 * references, every label set with every member name in it, and every VALUE
 * set with every number in it. There is no second declaration anywhere,
 * which is the entire argument -- a revision that can go stale silently is
 * worse than none, because a host trusts it.
 *
 * THE DIGEST REACHES FURTHER THAN ANY ONE REPLY, and only for the value
 * sets. A reply ships the crusher's rate table only while a CRUSH is loaded;
 * the digest marks it from FM1_FX_PKIND whatever is loaded, because a
 * regenerated fm1_crush_hz[] invalidates a cached profile whether or not the
 * instrument happens to have a crusher in it today. The walk's collection
 * pass has the one branch that does it.
 *
 * SEEDED with the four things INFO states that the stream does not: the
 * protocol number, PATCH_MAGIC, the image size and the block count. A magic
 * bump means the stored bytes changed meaning, which invalidates a profile
 * just as surely as a renamed control does.
 *
 * WHAT IT DELIBERATELY DOES NOT COVER is the snapshot half, and the digest
 * excludes it by CONSTRUCTION rather than by a rule somebody applies: with
 * br_digging set, br_ctrl_kind skips the live FX lookups and a dynamic slot
 * contributes its DECLARED name and kind plus the BR_CF_DYNAMIC bit, and
 * br_desc_eset emits a dynamic set's header without its members. So turning
 * a knob cannot move the revision -- which is what makes it safe to compute
 * once and cache -- and the records it leaves out are exactly the ones the
 * protocol already tells a host not to cache.
 *
 * COMPUTED ONCE, on the first HELLO. It is a full walk of 494 records with
 * no sends in it, so it costs a CRC over ~12 KB and no USB at all; doing it
 * at boot would only move the same work somewhere a player is waiting. The
 * cache is safe precisely because the result cannot depend on the patch. */
static uint16_t br_rev;
static uint8_t  br_rev_done;

static uint16_t br_desc_rev(void)
{
    uint8_t seed[5];
    uint32_t keep_crc, keep_dn, keep_gone;

    if (br_rev_done) return br_rev;

    /* A revision taken mid-reply would eat the reply's CRC. It cannot happen
     * -- HELLO and DESCRIBE are two frames and bridge_service runs one at a
     * time -- but the state is saved rather than assumed, because the cost
     * is three words and the failure would be a descriptor stream that fails
     * its own checksum. */
    keep_crc = br_dcrc; keep_dn = br_dn; keep_gone = br_dgone;

    seed[0] = BR_PROTO;
    seed[1] = PATCH_MAGIC;
    seed[2] = (uint8_t)(sizeof(patch_t) & 0xFFu);
    seed[3] = (uint8_t)(sizeof(patch_t) >> 8);
    seed[4] = (uint8_t)FM1_NBLOCK;

    br_digging = 1;
    br_dgone = 0;
    br_dcrc = ota_crc16(seed, sizeof seed, 0);
    br_desc_walk(0, (uint32_t)FM1_NBLOCK, 0, 0xFFFFu);
    br_rev = (uint16_t)br_dcrc;
    br_digging = 0;

    br_dcrc = keep_crc; br_dn = keep_dn; br_dgone = (uint8_t)keep_gone;
    br_rev_done = 1;
    return br_rev;
}

/* The whole instrument, one block, or one instance of one block.
 *
 * The narrow forms are what keeps the dynamic names cheap to refresh: a
 * TYPE change costs one block, not the whole walk. */
static void br_describe(const uint8_t *b, uint32_t n)
{
    uint32_t blk0 = 0, blk1 = (uint32_t)FM1_NBLOCK;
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
    br_desc_walk(blk0, blk1, i0, i1);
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
    if (write) {
        /* AND THE SHADOW MOVES WITH IT, so br_scan does not sell this byte
         * back to the host that just wrote it.
         *
         * Without this, every PARAM_SET produced a 45 CHANGE within 25 ms
         * carrying the value the host had supplied and already received in
         * this very reply. Harmless one at a time; under automation it
         * doubles the traffic, and the reply to the NEXT write queues behind
         * the echo. Measured: restoring 691 bytes left 9 of them unwritten,
         * with "no answer in 150 ms" against six different triples, on an
         * instrument whose worst MIDI gap was 1.4 ms and whose worst paint
         * was 6 -- so it was never a busy device, only a talkative one.
         *
         * The device is the right place to stop it. The plugin already
         * suppresses the echo on its own side, but it can only do so by
         * discarding a frame the instrument spent main-loop time building
         * and sending -- and a second host would still receive it.
         *
         * `value` is what the SETTER left, read back two lines above, so a
         * clamp enters the shadow as the clamp rather than as the host's
         * request. A genuine panel move still differs from this and is still
         * reported. */
        uint8_t *sh = (uint8_t *)&br_shadow;
        uint32_t off = FM1_BLOCK_IS_VOICE(blk)
                     ? BR_OFF_OF(br_shadow.p[0][0])
                       + (uint32_t)voice * FD_NPARAM + idx
                     : BR_OFF_OF(br_shadow.g[0]) + idx;
        sh[off] = value;
        midi_dirty = 1;
    }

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
 * only clock this frame should REST on is the 24 MHz CRYSTAL behind TIMER4
 * (hal/fm1_time.h), and that decision outlived the thing that prompted it.
 * The core figure was "[community]" hearsay at 240 MHz when this was
 * written; it is now read off PLL2 at 360 (hal/fm1_clk.h, 2026-12-01).
 * Shipping ticks was right anyway, and more right than it knew: a 50%
 * error in the core clock -- which is what had been sitting there all
 * along -- would have passed straight through a percentage computed on
 * either side of the cable, and every load figure this frame has ever
 * carried is untouched by the correction. So the frame carries ticks, the
 * frame count they were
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
/* 7: the eleven modulator readings at the end. Append-only, and the rev is
 * how a host knows whether to look -- an older plugin reads rev 6, stops
 * where rev 6 stopped, and never sees them. */
#define BR_TELE_REV  9u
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

    /* --- WHERE THE MODULATORS ARE RIGHT NOW (rev 7) ----------------------
     *
     * Eleven signed bytes: four LFOs, four modulation envelopes, three VCA
     * envelopes. This is what lets a host draw a moving dot on a control
     * and a live indicator on a modulator -- the two places the plugin
     * design explicitly forbade animating, because until now there was
     * nothing truthful to animate from.
     *
     * SOURCES, NOT SLOTS, which is the decision worth recording. The
     * obvious alternative is to send what each of the 32 matrix rows is
     * delivering (fm1_drone_mod_value). That is thirty-two readings where
     * this is eleven, it grows with the patch rather than being fixed, and
     * it is REDUNDANT: the host already walked the matrix, so it knows
     * every row's source, curve and amount and can derive the rest. Send
     * the few things it cannot compute and let it compute the many it can.
     *
     * COARSE ON PURPOSE. A byte is 1/256 of the range, which is finer than
     * a dot on a 60 px ring can show and far finer than the eye resolves
     * at the rate these arrive. Sixteen bits would double the cost of the
     * one part of this frame that is paid every poll.
     *
     * IT RIDES THE TELEMETRY CADENCE and is not a push. The device never
     * sends it unasked: a host that is not drawing modulators simply does
     * not poll, and it costs exactly nothing. br_param already sets
     * midi_dirty and the resulting repaint is the real throughput ceiling
     * here, so a self-clocked push at animation rate would be competing
     * with the screen for the main loop.
     *
     * The VCA is per voice and the rest are global, which is why the loop
     * below passes a voice only to the third group. */
    {
        uint8_t i;
        for (i = 0; i < FD_LFOS; i++)
            br_body[w++] = (uint8_t)(fm1_drone_src_value(
                (uint8_t)(FD_MD_SRC_LFO1 + i), 0) >> 8);
        for (i = 0; i < FD_MOD_ENVS; i++)
            br_body[w++] = (uint8_t)(fm1_drone_src_value(
                (uint8_t)(FD_MD_SRC_EN1 + i), 0) >> 8);
        for (i = 0; i < FD_VOICES; i++)
            br_body[w++] = (uint8_t)(fm1_drone_src_value(FD_MD_SRC_ENV, i) >> 8);
    }

    /* rev 8: THE FLOAT BENCH LOOP, and it goes HERE, at the very end.
     *
     * It went in beside its two integer siblings first, which is where it
     * belongs by meaning and is the wrong place by protocol: every field
     * after it shifted two bytes and the host read a 1,555,611-second
     * uptime off a frame whose own revision byte said it should be
     * trusted. APPEND-ONLY is the whole of the forward-compatibility
     * contract -- a rev-7 host must read a rev-8 frame unchanged -- and
     * "append" means at the end of the FRAME, not next to the related
     * thing. The host joins them back up; the wire does not have to. */
    w = br_w16(br_body, w, drone_bench_fpu_x10());   /* float loop, tenths */

    /* --- rev 9: THE PROGRAM CHANGE PATH, AND WHETHER IT IS SYNCED --------
     *
     * This exists because the rig asked for two numbers at 145 BPM: where a
     * program change landed relative to the bar line, and where the COMMIT
     * landed. The point of the pair is that the second should hold still
     * however much the first moves -- that is the entire claim quantised
     * commit makes, and it is not a claim anybody can hear being wrong by a
     * few milliseconds.
     *
     * BOTH ARE IN TICKS FROM A PULSE, not in milliseconds, because a pulse
     * is 17.2 ms at 145 BPM and the jitter being measured is smaller than
     * that. FM1_TICKS_PER_US is already in this frame; the host divides,
     * like everywhere else here.
     *
     *   arrive_phase  pulses into the bar when the PC landed, 0..95
     *   arrive_lag    ticks past that pulse
     *   commit_lag    ticks from the FIRING pulse to the patch being applied.
     *                 The commit's phase is not sent because it is zero by
     *                 construction: it happens inside the pulse handler.
     *
     * THE FLAGS BYTE IS THE DIAGNOSTIC THAT MATTERS MOST, and it is here
     * rather than inferred because the predicted first failure on the rig is
     * not a bug in any of this -- it is Sync left unticked for the device's
     * port in the DAW, which costs the instrument its clock and silently
     * demotes every quantised change to immediate. `synced` clear with a
     * patch landing instantly is that story in one byte, and without it the
     * symptom is indistinguishable from the feature not working.
     *
     * AND THE FRAME IS NOW 186 OF 192 BYTES. The next field added here does
     * not fit: br_body is BR_BODY_MAX and is shared with the receive path,
     * so whoever needs rev 10 has to raise that first and re-check what else
     * reads it. Appended at the end of the FRAME, per the rev-8 lesson
     * directly above -- not next to the MIDI counters it belongs with by
     * meaning. */
    w = br_w32(br_body, w, pc_commits);      /* commits landed since the clear */
    br_body[w++] = pc_last;                  /* the program last asked for */
    br_body[w++] = (uint8_t)pc_arrive_phase; /* pulses into the bar, 0..95 */
    w = br_w32(br_body, w, pc_arrive_lag);   /* ticks past that pulse */
    w = br_w32(br_body, w, pc_commit_lag);   /* firing pulse -> applied, ticks */
    br_body[w++] = (uint8_t)((xport.running ? 1u : 0u)
                             | (xport.synced ? 2u : 0u)
                             | (xport.armed  ? 4u : 0u)
                             | (br_staged    ? 8u : 0u));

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
     * A host sends a whole patch in a few milliseconds, so seconds of
     * silence means it is gone. Abandoning costs only the staging buffer, which the
     * next LOAD_BEGIN resets anyway along with br_got and br_seq, and the
     * live patch was never at risk: nothing reaches patch_apply until
     * LOAD_END has checked the CRC over a complete image. */
    if (br_loading && fm1_ms - br_t_load > BR_LOAD_MS)
        br_loading = 0;

    if (!br_sub || br_loading)
        return;

    /* THE PROGRAM CHANGE REPORT GOES FIRST, ahead of the scan interval.
     *
     * Everything below this is a 25 ms rate limit on parameter deltas, which
     * is right for a knob being turned and wrong for this: the report is the
     * message that STARTS the exchange, and every millisecond it waits comes
     * out of the bar the host has to find the patch and push it back. Sent
     * on the next poll instead, which is a fraction of a millisecond.
     *
     * Cleared before the send, not after. A send that fails drops the
     * subscription anyway, and a request left set would be re-sent for ever
     * to a host that is no longer listening. */
    if (br_pc_req) {
        uint8_t pgm = (uint8_t)(br_pc_req - 1u);
        br_pc_req = 0;
        br_body[0] = pgm;
        br_body[1] = br_pc_req_ch;
        if (br_send(BR_R_PC, br_body, 2u) < 0) {
            br_sub = 0;
            return;
        }
    }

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
