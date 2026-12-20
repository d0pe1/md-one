#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""FM-Bridge: read and restore MD-One patches over MIDI SysEx.

The device side is firmware/firmware/src/bridge.c; the frame format and the
command numbers are documented there and mirrored below.

    fm1_bridge.py info
    fm1_bridge.py dump  my.mdpatch
    fm1_bridge.py load  my.mdpatch
    fm1_bridge.py verify            # dump, restore, dump again, compare
    fm1_bridge.py bench             # the instrument's own counters, once
    fm1_bridge.py bench --clear     # ... and zero the peaks, starting a window
    fm1_bridge.py bench --watch     # ... repeating, so a peak can be seen settle
    fm1_bridge.py save              # write the patch to flash NOW (SHIFT+PATCH)
    fm1_bridge.py describe          # the instrument's own parameter descriptors
    fm1_bridge.py describe FX 0     # ... one block, or one instance of one
    fm1_bridge.py describe --full   # ... every one of the 494, listed
    fm1_bridge.py get FX 0 9        # one parameter, by (block, instance, control)
    fm1_bridge.py set FX 0 9 100    # ... and set it; the reply is what it holds

NOTHING HERE HARDCODES A PATCH LAYOUT. The sizes come from the device's own
INFO reply and are checked before a byte is sent, because the one way this
can fail quietly is by writing a patch built for another firmware into the
right number of bytes at the wrong offsets -- which loads cleanly and simply
sounds wrong. Needs mido with python-rtmidi.

AND NOTHING HERE HARDCODES A PARAMETER INDEX EITHER, now that DESCRIBE
exists. A control is named by (block, instance, control) -- three bytes
where the block is a declared enum, not a position in a table -- and the
device reports its own blocks, names, ranges, defaults and display kinds.
docs/dsp/HOST_CONTROL.md section 4 is the argument; the short of it is that
`G_FX_STRIDE` has gone 12 -> 14 -> 17 -> 25 and renumbered the entire global
table under every one of them, and a triple did not notice.
"""

import argparse
import queue
import time

ID = (0x7D, 0x4D, 0x31)          # non-commercial manufacturer ID, then "M1"

C_HELLO, C_DUMP, C_LOAD_BEGIN, C_LOAD_DATA, C_LOAD_END, C_SUBSCRIBE = 1, 2, 3, 4, 5, 6
C_TELEMETRY, C_PIPE, C_SAVE = 7, 8, 9
C_DESCRIBE, C_PARAM_GET, C_PARAM_SET = 0x0A, 0x0B, 0x0C
R_INFO, R_DATA, R_END, R_ACK, R_CHANGE, R_TELE = 0x41, 0x42, 0x43, 0x44, 0x45, 0x46
# The instrument's own report that a program change arrived. It is
# UNSOLICITED, like 45 CHANGE: it lands whenever the DAW sends one, so it
# interleaves with command replies and every reply path has to step over
# it. The plugin shipped a bug here -- it handled 49 on one of its three
# receive paths -- and this file had the same hole.
R_PC = 0x49
R_DESC, R_PARAM = 0x47, 0x48

T_CLEAR = 0x01                   # zero the peaks AFTER sampling them


def uid_of(b):
    """The 16-byte flash UID out of an INFO body, or None if it has none.

    ALL ONE BYTE IS THE FAILURE THE PART DOES NOT REPORT. A flash without the
    0x4B command answers all 0xFF or all 0x00 and sets no error, so a value
    that never varies is not an identity and is refused here rather than
    shown to somebody as one. The firmware makes the same check before it
    remembers the UID at all (platform.c, fm1_uid_remember).
    """
    if len(b) < 28:
        return None
    u = bytes(b[12:28])
    return None if len(set(u)) == 1 else u


def usb_serial_from_uid(uid):
    """The string Windows shows in Device Manager, from the raw UID.

    TWELVE BYTES, NOT SIXTEEN, and the first four XORed with the last four.
    The USB serial is a FOLD of the UID, not the UID -- see usb.c
    usb_serial_set. Repeated here so this tool prints the exact string a
    person can read off the device's PnP instance path and compare, instead
    of a second spelling of the same number that only looks wrong.
    """
    if not uid:
        return None
    return "".join("%02X" % (uid[k] ^ (uid[12 + k] if k < 4 else 0)) for k in range(12))

FEAT_PARAM = 0x01                # DESCRIBE / PARAM_GET / PARAM_SET are there
FEAT_ENUM = 0x02                 # 04 ESET label sets, and a descriptor revision
FEAT_UNIT = 0x04                 # 05 VSET value sets: what a position is WORTH

ACK = {
    0: "ok",
    1: "chunks arrived out of order",
    2: "more bytes than the patch holds",
    3: "the image did not check",
    4: "the host and the firmware disagree about the patch",
    5: "data without a begin",
    6: "no parameter has that (block, instance, control)",
}

CHUNK = 112

# Descriptor record tags -- br_desc_block / br_desc_ctrl / br_desc_field.
D_BLOCK, D_CTRL, D_FIELD, D_ESET, D_VSET = 0x01, 0x02, 0x03, 0x04, 0x05

BF_VOICE = 0x01                  # instances are voice-major: voice = inst/per
CF_DYNAMIC = 0x01                # the name follows the channel's loaded TYPE
CF_INERT = 0x02                  # ... and this type does not use the slot
EF_DYNAMIC = 0x01                # a label set whose members follow the TYPEs
EF_BANDED  = 0x02                # members are RANGES of a 0..127 knob, each
                                 # carrying the lowest value that selects it
EF_CONT    = 0x04                # ONE MEMBER PER CONTROL VALUE -- member i
                                 # labels value i, all 128. A host draws a
                                 # KNOB with the member as its readout, not a
                                 # list. The delay's SPREAD: a fraction
                                 # composed per value, so there is no table to
                                 # enumerate and a dropdown would be the wrong
                                 # widget for a continuous control.
                                 #
                                 # The LOOKUP needs nothing special -- the
                                 # member index IS the value, which is what
                                 # label_of already does for an unbanded set.
                                 # Only the widget differs, which is the whole
                                 # reason the flag is on the wire.
VF_DYNAMIC = 0x01                # a value set computed from the patch (the
                                 # reverb's decay needs the channel's ROOM)
VF_INTERP = 0x02                 # the Q8 fine layer interpolates linearly
                                 # between two published values

def load_kinds():
    """How a value is SHOWN -- the K_* enum in dsp/engine/fm1_params.h.

    Read out of the header rather than mirrored here, for the reason
    load_names() gives: a list copied into this file is a list that goes
    stale, and a kind byte printed under the wrong name is a lie with a
    confident face. Nothing addresses by kind -- the device sends the number
    and the number is what matters -- so a header that cannot be read costs
    only the spelling.
    """
    import os
    import re
    h = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                     "..", "dsp", "engine", "fm1_params.h")
    try:
        src = open(h, encoding="utf-8", errors="replace").read()
    except OSError:
        return {}
    m = re.search(r"enum\s*\{\s*\n\s*K_NUM\b(.*?)\n\};", src, re.S)
    if not m:
        return {}
    body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
    names = re.findall(r"\bK_([A-Z0-9_]+)", "K_NUM" + body)
    return {i: n for i, n in enumerate(names)}


KIND = load_kinds()


def kind_name(k):
    return KIND.get(k) or "kind %d" % k


def pack7(data):
    """8-to-7, LSB first -- ota_pack7 in firmware/firmware/src/ota.c."""
    out, acc, nb = bytearray(), 0, 0
    for b in data:
        acc |= b << nb
        nb += 8
        while nb >= 7:
            out.append(acc & 0x7F)
            acc >>= 7
            nb -= 7
    if nb:
        out.append(acc & 0x7F)
    return bytes(out)


def unpack7(data):
    out, acc, nb = bytearray(), 0, 0
    for b in data:
        acc |= (b & 0x7F) << nb
        nb += 7
        if nb >= 8:
            out.append(acc & 0xFF)
            acc >>= 8
            nb -= 8
    return bytes(out)


def crc16(data):
    """poly 0x1021, init 0 -- ota_crc16, so both ends check the same way."""
    c = 0
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


def parse_desc(stream):
    """A record stream -> (blocks by id, controls, patch fields, label sets,
    value sets).

    TAG, LENGTH, payload, and every name is length-prefixed. Between the two
    an old tool skips a record type a newer instrument invented AND a field
    appended after the name of one it does know -- the same append-only rule
    the telemetry frame follows, and the reason this can be parsed by a host
    written before either existed. Both halves of that rule are exercised
    here: `04` ESET is a record type that did not exist, and a control's
    label-set reference is a byte appended after its name. A tool built
    against the older firmware skips each by its length and is unaffected.

    `sets` is {id: {"flags", "total", "names": [...]}}. A set arrives in as
    many records as its members need -- a record's LEN is one byte and
    Braids' 48 shapes and the matrix's 203 targets both overflow it -- so
    each carries `first`, the member index it starts at, and `total`, the
    whole size. Reassembled here, checked for holes by the caller.

    `vsets` is the same shape one level on: {id: {"flags", "kind", "dec",
    "fmt", "unit", "total", "values": {step: number}}}. Where a label set
    says what step 4 of SOURCE is CALLED, a value set says what step 72 of
    F1 CUT is WORTH -- 1,046,500 milli-hertz, which is 1046.500 Hz. Chunked
    and rejoined by `first` for the same reason.
    """
    def name_at(p, i):
        return p[i + 1:i + 1 + p[i]].decode("ascii", "replace")

    blocks, controls, fields, sets, vsets, i = {}, [], {}, {}, {}, 0
    while i + 2 <= len(stream):
        tag, n = stream[i], stream[i + 1]
        p = stream[i + 2:i + 2 + n]
        i += 2 + n
        if len(p) != n:
            raise SystemExit("a descriptor record ran off the end of the stream")
        if tag == D_BLOCK:
            blocks[p[0]] = {
                "id": p[0], "flags": p[1], "per": p[2],
                "ninst": p[3], "nctl": p[4], "name": name_at(p, 5),
            }
        elif tag == D_CTRL:
            controls.append({
                "block": p[0], "inst": p[1], "ctl": p[2],
                "max": p[3], "def": p[4], "kind": p[5], "flags": p[6],
                "off": p[7] | (p[8] << 8), "name": name_at(p, 9),
                # APPENDED AFTER THE NAME: which label set this control's
                # values are drawn from, 0 for a control that is not an
                # enumeration. Read only if the record is long enough to
                # carry it, which is the append-only rule from the reading
                # end -- an instrument that predates label sets simply
                # reports none.
                "set": (p[10 + p[9]] if len(p) > 10 + p[9] else 0),
                # AND ONE MORE, appended after that one: which VALUE set
                # this control's numbers come from, 0 for a control that is
                # a plain step count or an enumeration. Same rule, one byte
                # further on -- an instrument that predates value sets
                # reports none and a host shows the raw 0..127.
                "vset": (p[11 + p[9]] if len(p) > 11 + p[9] else 0),
            })
        elif tag == D_ESET:
            # A MEMBER NAME LIST -- what a host shows instead of "SOURCE = 4".
            # Sent ONCE per reply however many controls reference it: the
            # thirty-two matrix slots share one 13-name source list and one
            # 203-name target list, and inlining those into each control
            # record would have put ~52 KB on a wire whose whole walk is 9.
            #
            # A BANDED SET (EF_BANDED) is the same record with one extra
            # LEADING byte per member: the lowest control value that selects
            # it. The control is still 0..127 -- the members are RANGES of
            # it, not values of it -- so a host draws segments and writes a
            # band's first value while a DAW envelope still sweeps all 128
            # steps. Reading the flag is not optional: without it that value
            # byte is mistaken for a name length and the set decodes to
            # nonsense.
            e = sets.setdefault(p[0], {"flags": p[1], "total": p[2],
                                       "names": {}, "first": {}})
            e["flags"], e["total"] = p[1], p[2]
            e.setdefault("first", {})
            banded = bool(p[1] & EF_BANDED)
            j, k = 5, p[4]
            for m in range(k):
                if banded:
                    e["first"][p[3] + m] = p[j]
                    j += 1
                e["names"][p[3] + m] = name_at(p, j)
                j += 1 + p[j]
        elif tag == D_VSET:
            # WHAT A KNOB POSITION IS WORTH, as a scaled integer in a real
            # unit. The device's own arithmetic, because nothing else is
            # exact: the knob-to-hertz map is a generated table in dsp/, and
            # a host that re-derived it would print a number the instrument
            # does not produce.
            #
            #   set, flags, kind, dec, fmt, total, first, n, unit, values
            #
            # `fmt` is the field width in bytes (low nibble) with bit 7 set
            # for signed; values are little-endian two's complement. Sent
            # once per reply however many controls point at it -- sixty-two
            # controls are K_PCT and eleven are K_HZ.
            e = vsets.setdefault(p[0], {"flags": p[1], "kind": p[2],
                                        "dec": p[3], "fmt": p[4],
                                        "total": p[5], "unit": "",
                                        "values": {}})
            e["flags"], e["kind"], e["dec"] = p[1], p[2], p[3]
            e["fmt"], e["total"] = p[4], p[5]
            e["unit"] = name_at(p, 8)
            w = p[4] & 0x0F
            signed = bool(p[4] & 0x80)
            j = 9 + p[8]
            for m in range(p[7]):
                raw = int.from_bytes(p[j:j + w], "little", signed=signed)
                e["values"][p[6] + m] = raw
                j += w
        elif tag == D_FIELD:
            # WHERE THE PATCH IMAGE KEEPS THINGS, taken off the real struct
            # by the device. This is what joins a 45 CHANGE offset to a
            # control, and it is also the only declaration anywhere of the
            # field ORDER -- which until now every host hardcoded.
            fields[name_at(p, 4)] = {"off": p[0] | (p[1] << 8),
                                     "len": p[2] | (p[3] << 8)}
        # Any other tag is from a newer instrument and is skipped by its
        # length, which is the whole reason the records carry one.
    return blocks, controls, fields, sets, vsets


def member_name(sets, ctrl, value):
    """What value `value` of control `ctrl` is CALLED, or None.

    THE JOIN THE WHOLE RECORD TYPE EXISTS FOR, and the reference decoder a
    plugin can be checked against. None means the control is not an
    enumeration, or the instrument predates label sets, or the value is past
    the end of the set -- all three are "show the number", which is what a
    host did for every one of these before.

    A BANDED set is looked up differently and has to be: its members are
    ranges, so the member is the LAST breakpoint at or below the value, not
    the one whose index equals it. Looking a banded set up by index would
    silently return the wrong word for 124 of the 128 positions -- and the
    four it happened to get right would make it look like it worked.
    """
    e = sets.get(ctrl.get("set", 0)) if ctrl else None
    if not e:
        return None
    if e["flags"] & EF_BANDED:
        best = None
        for m, lo in sorted(e.get("first", {}).items(), key=lambda kv: kv[1]):
            if lo <= value:
                best = m
        return e["names"].get(best) if best is not None else None
    return e["names"].get(value)


def value_raw(vsets, ctrl, value, fine=0):
    """The device's own number for `value` (+ a Q8 fraction), or None.

    THE JOIN THE VSET RECORDS EXIST FOR, and the reference a plugin is
    checked against. None means the control is a plain step count, or an
    enumeration (which has a label set instead), or the instrument predates
    value sets -- all three are "show the 0..127", which is what every host
    did for every control before.

    THE FINE LAYER IS ONE DECLARED RULE and this is it: between two published
    entries the reading moves linearly in the set's own unit, which is the
    SAME interpolation the panel runs (fm1_quant_q8) in the SAME unit. That
    is why the units are micro-milliseconds and milli-hertz rather than the
    obvious ones -- interpolating whole milliseconds would not reproduce
    "1.133ms". A set without VF_INTERP has no fine layer behind it and the
    fraction is ignored.
    """
    e = vsets.get(ctrl.get("vset", 0)) if ctrl else None
    if not e:
        return None
    a = e["values"].get(value)
    if a is None:
        return None
    if not fine or not (e["flags"] & VF_INTERP):
        return a
    b = e["values"].get(value + 1, a)
    return a + ((b - a) * fine >> 8)


def value_fmt(e, step):
    """One step of a value set, spelled -- the set itself, not a control."""
    raw = e["values"].get(step)
    if raw is None:
        return "-"
    return "%.*f%s" % (e["dec"], raw / (10.0 ** e["dec"]), e["unit"])


def value_text(vsets, ctrl, value, fine=0):
    """...spelled, as `dec` says to spell it: raw / 10^dec, then the unit.

    Deliberately literal. "540 ms" against "0.54 s" is a presentation
    choice and belongs to whoever is drawing the knob; what the device
    promises is the number and the unit it is in.
    """
    e = vsets.get(ctrl.get("vset", 0)) if ctrl else None
    raw = value_raw(vsets, ctrl, value, fine)
    if raw is None:
        return None
    return "%.*f%s" % (e["dec"], raw / (10.0 ** e["dec"]), e["unit"])


class Bridge:
    """A connection to ONE MD-One.

    THE DEFAULT MATCH IS "MD-One", NOT "FM-1", and that is a safety gate
    rather than a tidier string.

    An FM-1 running somebody else's firmware -- the stock one, SLOOP, or a
    build in progress on the next bench over -- also enumerates with "FM-1"
    in its port name. Matching on that and taking the first hit means every
    `set` in this tool goes to whichever device Windows happened to list
    first, with no indication which one that was. The MD-One's port carries
    its product name ("MD-One FM-1 17"), so matching on that distinguishes
    the unit by construction.

    `--port FM-1` restores the old behaviour for anyone who needs it, which
    is the right way round: the loose match is now the thing you ask for.
    """

    def __init__(self, match="MD-One"):
        import mido
        self.mido = mido
        self.q = queue.Queue()
        self.pushed = []             # CHANGE frames that arrived mid-reply
        self.pcs = []                # 49 PC frames that arrived mid-reply
        ins = [n for n in dict.fromkeys(mido.get_input_names()) if match in n]
        outs = [n for n in dict.fromkeys(mido.get_output_names()) if match in n]
        if not ins or not outs:
            raise SystemExit(
                "no device matching %r. ports in: %s / out: %s"
                % (match, list(mido.get_input_names()),
                   list(mido.get_output_names())))
        # AMBIGUITY IS REFUSED, NOT RESOLVED. This took ins[0] silently, so
        # two matching devices meant a coin toss nobody saw land. There is no
        # safe way to pick, and picking wrong writes parameters into the
        # wrong instrument.
        if len(ins) > 1:
            raise SystemExit("%d ports match %r -- narrow it with --port:%s"
                             % (len(ins), match,
                                "".join("\n  " + n for n in ins)))
        self.inp = mido.open_input(ins[0], callback=self._rx)
        self.out = mido.open_output(outs[0])
        self.port = ins[0]

    def _rx(self, msg):
        if msg.type == "sysex":
            self.q.put(bytes(msg.data))

    def close(self):
        self.inp.close()
        self.out.close()

    def send(self, cmd, body=b""):
        data = bytes(ID) + bytes([cmd]) + pack7(body)
        self.out.send(self.mido.Message("sysex", data=data))

    def recv(self, timeout=3.0):
        """The next frame addressed to us; anything else is somebody else's."""
        end = time.time() + timeout
        while True:
            left = end - time.time()
            if left <= 0:
                raise SystemExit("the MD-One did not answer")
            try:
                d = self.q.get(timeout=left)
            except queue.Empty:
                raise SystemExit("the MD-One did not answer")
            if len(d) >= 4 and tuple(d[:3]) == ID:
                return d[3], unpack7(d[4:])

    def reply(self, timeout=3.0):
        """The next frame that is an ANSWER, setting pushed CHANGEs aside.

        A subscribed host gets 45 CHANGE frames whenever anything moves, and
        they interleave with command replies -- a PARAM_SET is itself a
        change, so setting a parameter while subscribed pushes a delta that
        arrives either side of its own reply. Treating one of those as a
        malformed answer is a bug a plugin would hit on its first automation
        pass.

        They are KEPT, not dropped: a delta thrown away here is a delta the
        host's mirror of the patch never hears about, and the mirror is what
        names the FX slots. changes() drains these before it reads the port.
        """
        end = time.time() + timeout
        while True:
            cmd, body = self.recv(max(end - time.time(), 0.01))
            if cmd == R_CHANGE:
                self.pushed.append(body)
            elif cmd == R_PC:
                self.pcs.append(body)
            else:
                return cmd, body

    def expect_ack(self, what):
        cmd, body = self.reply()
        if cmd != R_ACK or not body:
            raise SystemExit("%s: expected an ack, got command 0x%02X" % (what, cmd))
        if body[0] != 0:
            raise SystemExit("%s: %s" % (what, ACK.get(body[0], "error %d" % body[0])))

    def info(self):
        self.send(C_HELLO)
        cmd, b = self.reply()
        if cmd != R_INFO or len(b) < 8:
            raise SystemExit("not an INFO reply (command 0x%02X)" % cmd)
        # Byte 8 onward is appended, so `len(b) >= 8` stays the gate and a
        # rev that predates the parameter address simply reports no features.
        return {
            "proto": b[0], "magic": b[1], "voices": b[2],
            "params": b[3], "globals": b[4] | (b[5] << 8),
            "bytes": b[6] | (b[7] << 8),
            "feat": b[8] if len(b) > 8 else 0,
            "blocks": b[9] if len(b) > 9 else 0,
            # THE DESCRIPTOR SET'S REVISION. Appended, like every byte above
            # it, so an instrument that predates it reports 0 -- which a host
            # reads as "cannot validate a cache, walk it".
            "rev": (b[10] | (b[11] << 8)) if len(b) > 11 else 0,
            # THE FLASH PART'S FACTORY UID, 16 bytes, appended after the
            # descriptor revision. A firmware that predates it sends 12 bytes
            # and reports None, which is not a fault: it is every build
            # before 2026-12-13, and the only way to tell two of those apart
            # is still the port name.
            "uid": uid_of(b),
            "serial": usb_serial_from_uid(uid_of(b)),
        }

    def describe(self, block=None, inst=None):
        """The device's descriptors: (blocks, controls, fields, sets, vsets).

        `blocks`   dicts keyed by id: name, flags, per, ninst, nctl
        `controls` dicts in walk order: block, inst, ctl, max, def, kind,
                   flags, off, name, set, vset
        `fields`   the patch image's own layout, keyed by field name
        `sets`     label sets keyed by id: the member names a host shows
                   instead of a bare integer
        `vsets`    value sets keyed by id: what each of a control's 0..127
                   positions is WORTH, in a real unit, as the device
                   computes it

        The stream is a sequence of TAG, LEN, payload records so a host can
        skip a record type it does not know; the CRC at the end covers the
        concatenation, exactly as it does for a patch dump.
        """
        body = b""
        if block is not None:
            body = bytes([block]) + (bytes([inst]) if inst is not None else b"")
        self.send(C_DESCRIBE, body)

        stream, seq, want = bytearray(), 0, None
        while True:
            cmd, b = self.reply()
            if cmd == R_DESC:
                if b[0] != seq:
                    raise SystemExit("descriptor frame %d arrived out of order" % b[0])
                stream += b[2:2 + b[1]]
                seq += 1
            elif cmd == R_END:
                want = b[0] | (b[1] << 8)
                break
            elif cmd == R_ACK:
                raise SystemExit("describe: %s" % ACK.get(b[0], "error %d" % b[0]))
            else:
                raise SystemExit("unexpected command 0x%02X during describe" % cmd)
        got = crc16(stream)
        if got != want:
            raise SystemExit("the descriptors did not check: %04X against %04X"
                             % (got, want))

        return parse_desc(stream)

    def block_table(self, nblocks):
        """Just the block records, without the 494 controls behind them.

        One narrow DESCRIBE per block -- instance 0 only -- because that is
        what a `get FX 0 9` needs to turn "FX" into a block id, and walking
        the whole instrument to spell one word would be absurd.
        """
        out = {}
        for i in range(nblocks):
            blocks = self.describe(i, 0)[0]
            out.update(blocks)
        return out

    def param_get(self, blk, inst, ctl):
        self.send(C_PARAM_GET, bytes([blk, inst, ctl]))
        return self._param_reply(blk, inst, ctl)

    def param_set(self, blk, inst, ctl, value):
        """Write one parameter. The reply is what it holds AFTER clamping --
        the setter clamps to the parameter's max exactly as a knob does, and
        a host that wrote 200 into a 0..9 destination needs to be told."""
        self.send(C_PARAM_SET, bytes([blk, inst, ctl, value]))
        return self._param_reply(blk, inst, ctl)

    def _param_reply(self, blk, inst, ctl):
        cmd, b = self.reply()
        if cmd == R_ACK:
            raise SystemExit("(%d,%d,%d): %s"
                             % (blk, inst, ctl, ACK.get(b[0], "error %d" % b[0])))
        if cmd != R_PARAM or len(b) < 4:
            raise SystemExit("expected a parameter, got command 0x%02X" % cmd)
        if (b[0], b[1], b[2]) != (blk, inst, ctl):
            raise SystemExit("asked for (%d,%d,%d), was answered about (%d,%d,%d)"
                             % (blk, inst, ctl, b[0], b[1], b[2]))
        return b[3]

    def dump(self):
        self.send(C_DUMP)
        buf, want = bytearray(), None
        while True:
            cmd, b = self.reply()
            if cmd == R_DATA:
                seq, n = b[0], b[2]
                if seq != len(buf) // CHUNK:
                    raise SystemExit("chunk %d arrived out of order" % seq)
                buf += b[3:3 + n]
            elif cmd == R_END:
                want = b[0] | (b[1] << 8)
                break
            else:
                raise SystemExit("unexpected command 0x%02X during a dump" % cmd)
        got = crc16(buf)
        if got != want:
            raise SystemExit("the dump did not check: %04X against %04X" % (got, want))
        return bytes(buf)

    def telemetry(self, clear=False):
        """One TELE frame, parsed. `clear` zeroes the peaks after sampling."""
        self.send(C_TELEMETRY, bytes([T_CLEAR if clear else 0]))
        cmd, b = self.reply()
        if cmd != R_TELE:
            raise SystemExit("expected telemetry, got command 0x%02X" % cmd)
        return parse_tele(b)

    def save(self):
        """Write the patch to flash now -- what SHIFT + PATCH does.

        Here so the one expensive thing the instrument does can be provoked
        from a host while the telemetry window is open. It erases a 4 KiB
        sector with the interrupts off, so expect the sound to break.
        """
        self.send(C_SAVE)
        self.expect_ack("save")

    def pipe(self, on):
        """Throw the FX rack pipeline. One block of latency for the rack's
        whole cost leaving core 0; see Drone::SetPipeline. Not stored, and
        off at every boot."""
        self.send(C_PIPE, bytes([1 if on else 0]))
        self.expect_ack("pipeline")

    def subscribe(self, on=True):
        self.send(C_SUBSCRIBE, bytes([1 if on else 0]))
        self.expect_ack("subscribe")

    def changes(self, timeout):
        """Deltas the device pushed, as (offset, bytes). [] on a quiet tick.

        Only CHANGE frames; an ack or a dump arriving here would mean the
        two ends are out of step, and silently eating it would hide that.
        """
        if self.pushed:
            b = self.pushed.pop(0)   # arrived while a reply was awaited
        else:
            try:
                cmd, b = self.recv(timeout)
            except SystemExit:
                return []
            if cmd != R_CHANGE:
                raise SystemExit("expected a change, got command 0x%02X" % cmd)
        out, i = [], 0
        while i + 3 <= len(b):
            off = b[i] | (b[i + 1] << 8)
            n = b[i + 2]
            out.append((off, b[i + 3:i + 3 + n]))
            i += 3 + n
        return out

    def load(self, patch):
        self.send(C_LOAD_BEGIN, bytes([len(patch) & 0xFF, len(patch) >> 8]))
        self.expect_ack("begin")
        for seq, off in enumerate(range(0, len(patch), CHUNK)):
            part = patch[off:off + CHUNK]
            self.send(C_LOAD_DATA, bytes([seq, len(part)]) + part)
            self.expect_ack("chunk %d" % seq)
        c = crc16(patch)
        self.send(C_LOAD_END, bytes([c & 0xFF, c >> 8]))
        self.expect_ack("apply")


def load_names():
    """Parameter names, read out of dsp/engine/fm1_params.h.

    A stop-gap until the device can dump its own descriptors: the names
    belong to the firmware, and a copy kept here would go stale the first
    time a control is added. Parsing the header at least fails loudly -- a
    count that disagrees with the device's INFO is caught below -- where a
    hardcoded list would quietly mislabel everything after the new entry.
    """
    import os
    import re
    h = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                     "..", "dsp", "engine", "fm1_params.h")
    try:
        src = open(h, encoding="utf-8", errors="replace").read()
    except OSError:
        return None, None

    def syms(term):
        i = src.index("\n    " + term + "\n};")
        j = src.rindex("enum {", 0, i)
        body = re.sub(r"/\*.*?\*/", "", src[j + 6:i], flags=re.S)
        out, nxt = {}, 0
        for tok in body.replace("\n", " ").split(","):
            tok = tok.strip()
            if not tok:
                continue
            if "=" in tok:
                tok, val = tok.split("=", 1)
                nxt, tok = int(val.strip(), 0), tok.strip()
            out[nxt] = tok
            nxt += 1
        return out

    try:
        named = dict(re.findall(r"\[\s*([A-Za-z0-9_]+)\s*\]\s*=\s*\{\s*\"([^\"]*)\"", src))
        p = {i: named.get(s, s) for i, s in syms("NPARAM").items()}
        g = {i: named.get(s, s) for i, s in syms("NGPARAM").items()}
        return p, g
    except (ValueError, KeyError):
        return None, None


def load_fx():
    """The FX rack's block layout and its per-type slot names.

    An effect slot has no fixed name: slot 2 is DECAY on a reverb, FEEDBK on
    a delay and BITS on a crusher. Naming one means knowing what the channel
    currently IS, which is why a flat index table cannot do it and why this
    reads FM1_FX_PN out of fm1_route.h instead.
    """
    import os
    import re
    d = os.path.dirname(os.path.abspath(__file__))
    try:
        rt = open(os.path.join(d, "..", "dsp", "engine", "fm1_route.h"),
                  encoding="utf-8", errors="replace").read()
        pm = open(os.path.join(d, "..", "dsp", "engine", "fm1_params.h"),
                  encoding="utf-8", errors="replace").read()
    except OSError:
        return None

    def const(src, name):
        m = re.search(r"#define\s+%s\s+(\w+)" % name, src)
        return int(m.group(1)) if m and m.group(1).isdigit() else None

    try:
        types = re.search(r"FM1_FXNAME\[FX_NTYPES\]\s*=\s*\{(.*?)\}", rt, re.S)
        types = re.findall(r'"([^"]*)"', types.group(1))
        body = re.search(r"FM1_FX_PN\[FX_NTYPES\]\[FM1_FX_NPARM\]\s*=\s*\{(.*?)\n\};",
                         rt, re.S).group(1)
        rows = [re.findall(r'"([^"]*)"', r)
                for r in re.findall(r"FXP\((.*?)\)", body, re.S)]
        base = re.search(r"#define\s+G_FX_BASE\s+(\w+)", pm).group(1)
        return {
            "types": types, "slots": rows,
            "base_sym": base,
            "stride": const(pm, "G_FX_STRIDE"),
            "p1": const(pm, "G_FX_P1"),
            "nparm": const(pm, "FM1_FX_NPARM"),
        }
    except (AttributeError, ValueError):
        return None


P_NAME, G_NAME = load_names()
FX = load_fx()


def fx_global_name(gi, nfo, state):
    """An FX-block global, named by what its channel currently holds.

    Returns None when gi is not in the rack, or when the slot is one this
    effect does not use -- the caller falls back to the flat table then.
    `state` is the host's mirror of the patch, which is where the channel's
    TYPE is read from; without it a slot cannot be named at all.
    """
    if not FX or state is None or not G_NAME:
        return None
    base = next((i for i, n in G_NAME.items() if n == "FX1 TYPE"), None)
    if base is None:
        return None
    off = gi - base
    stride, p1, nparm = FX["stride"], FX["p1"], FX["nparm"]
    if off < 0 or off >= 4 * stride:
        return None
    ch, j = off // stride, off % stride
    if not (p1 <= j < p1 + nparm):
        return None                      # TYPE or a cable: the flat name is right
    # The channel's type byte lives at the block's first global.
    gbase = 1 + 2 * nfo["voices"] + nfo["voices"] * nfo["params"]
    t = state[gbase + base + ch * stride]
    if t >= len(FX["types"]):
        return None
    slot = FX["slots"][t][j - p1]
    if slot in ("----", ""):
        return "FX%d %s %s" % (ch + 1, FX["types"][t], "slot %d" % (j - p1))
    return "FX%d %s %s" % (ch + 1, FX["types"][t], slot)


def where(off, nfo, state=None):
    """A patch offset as something a person can read.

    The layout is patch_t in firmware/firmware/src/drone.c -- magic, note[],
    on[], p[voice][param], g[], fine[voice][param] -- and every bound comes
    from the INFO reply, so this follows the firmware rather than guessing.
    """
    nv, np, ng = nfo["voices"], nfo["params"], nfo["globals"]
    # The names are only trusted if the header agrees with the device about
    # how many there are. A header from a different build would name every
    # parameter after the first added one wrongly, which is worse than
    # printing numbers.
    pn = P_NAME if P_NAME and len(P_NAME) == np else None
    gn = G_NAME if G_NAME and len(G_NAME) == ng else None

    def pname(i):
        v, k = i // np, i % np
        return "v%d %s" % (v, pn[k] if pn else "param %d" % k)

    for name, size, fmt in (
        ("magic", 1, lambda i: "magic"),
        ("note", nv, lambda i: "v%d NOTE" % i),
        ("on", nv, lambda i: "v%d GATE" % i),
        ("p", nv * np, pname),
        ("g", ng, lambda i: (fx_global_name(i, nfo, state)
                             or (gn[i] if gn else "global %d" % i))),
        ("fine", nv * np, lambda i: pname(i) + " (fine)"),
    ):
        if off < size:
            return fmt(off)
        off -= size
    return "past the end of the patch (%d)" % off


# --- telemetry -------------------------------------------------------------
#
# The device side is br_telemetry in firmware/firmware/src/bridge.c, and the
# argument for this shape is written out there. The short of it: the frame
# carries RAW 24 MHz TICKS and the numbers needed to divide them, never a
# percentage derived from a core clock. That was written when the core
# figure was "[community]" hearsay at 240 MHz; it has since been read off
# PLL2 at 360 (firmware/hal/fm1_clk.h, 2026-12-01). The shape was right
# regardless -- a 50% error in the clock would have passed straight through
# a percentage computed on either side, and not one load figure this tool
# has ever printed is affected by the correction.
#
# What IS trustworthy is TIMER4, free-running off the 24 MHz crystal, and the
# 44100 Hz the DAC is clocked at. Both arrive in the frame rather than being
# written down here, so this tool cannot drift away from the firmware the way
# a mirrored constant does.

TELE_LEN = 186                   # BR_TELE_REV 9; a longer frame is a newer one
TELE_LEN_REV8 = 171              # what a rev-8 instrument sends
TELE_LEN_REV7 = 169              # what a rev-7 instrument sends
TELE_LEN_REV6 = 158              # what a rev-6 instrument sends
TELE_LEN_REV5 = 138              # what a rev-5 instrument sends
TELE_LEN_REV4 = 106              # what a rev-4 instrument sends

TELE_FIELDS = (
    # (name, offset, width) -- br_telemetry writes them in this order, LE.
    ("load_ticks",       1, 4), ("load_peak",       5, 4),
    ("load_frames",      9, 2), ("load_peak_frames", 11, 2),
    ("load_blocks",     13, 4), ("midi_gap_peak",  17, 4),
    ("paint_peak",      21, 4), ("tele_ticks",     25, 4),
    ("ticks_per_us",    29, 1), ("fs",             30, 4),
    ("mips_x10",        34, 2), ("alu_mips_x10",   36, 2),
    ("bench_level",     38, 1), ("bench_levels",   39, 1),
    ("split",           40, 1), ("voices",         41, 1),
    ("cpu1",            42, 1), ("c1_trace",       43, 4),
    ("uptime_ms",       47, 4), ("dirty",          51, 1),
    # rev 2: the input path. What was ASKED of the instrument, against what
    # it absorbed -- the numbers the throughput complaint needs and which
    # rev 1 had no field for.
    ("midi_rx",         52, 4), ("midi_proc",      56, 4),
    ("midi_drop",       60, 4), ("midi_held",      64, 4),
    ("midi_svc_peak",   68, 4), ("midi_burst_peak", 72, 2),
    ("midi_hw",         74, 1), ("midi_q",         75, 1),
    # rev 3: the schedule. What the audio render competes with, and the one
    # counter that says whether it ever lost -- late_blocks. The rest are the
    # diagnosis: how long audio waited to start, what the 10 kHz timer costs
    # per tick and how many of its ticks land inside a render, how long the
    # panel ever went unscanned, and what the second core's worst wait was.
    ("late_blocks",     76, 4), ("isr_entry_lag",  80, 4),
    ("t5_peak",         84, 4), ("t5_in_audio",    88, 4),
    ("t5_gap_peak",     92, 4), ("c1_wait_max",    96, 4),
    ("uac_missed",     100, 4),
    # rev 4: the FX pipeline. `pipe` is what was asked for, `pipe_live` is
    # what the last block managed -- they differ whenever there is no
    # worker, no split, or core 1 was held after a lost job, and in all of
    # those the rack is back on core 0 and the 5.804 ms is not being paid.
    ("pipe",           104, 1), ("pipe_live",     105, 1),
)

# rev 5: the gap's WITNESS. t5_gap_peak has read 17.5 ms since it existed and
# a peak alone cannot tell a long `cli` from a spin on a dead peripheral from
# a wait on the second core. These name the suspect instead of narrowing it.
TELE_FIELDS_R5 = (
    ("gap_big",        106, 4), ("gap_last",      110, 4),
    ("gap_where",      114, 4), ("gap_wisr",      118, 4),
    ("gap_at_ms",      122, 4), ("lcd_timeouts",  126, 4),
    ("p33_timeouts",   130, 4), ("c1_bad",        134, 4),
)

# rev 6: what a SAVE costs. settings_save erases a 4 KiB sector with the
# interrupts off, and the firmware has quoted "~50 ms" for that since it was
# written without ever measuring it. These four measure it.
TELE_FIELDS_R6 = (
    ("saves",          138, 4), ("erase_us",      142, 4),
    ("prog_us",        146, 4), ("save_ticks",    150, 4),
    ("quiet_ms",       154, 4),
)

# rev 7: where the modulators are, as eleven SIGNED bytes -- four LFOs, four
# modulation envelopes, three VCA envelopes. Sources, not matrix slots: a
# host that has walked the matrix already knows every row's source, curve and
# amount, so it can derive what each row delivers from these eleven and does
# not need thirty-two readings to do it.
TELE_MODS = (
    [("LFO%d" % (i + 1), 158 + i) for i in range(4)]
    + [("EN%d" % (i + 1), 162 + i) for i in range(4)]
    + [("VCA%d" % (i + 1), 166 + i) for i in range(3)]
)


def s8(v):
    """One of the modulator bytes as a signed value."""
    return v - 256 if v > 127 else v


CPU1 = {0: "never started", 1: "up", 2: "bad job", 3: "timed out"}

# The crumbs, as platform.c numbers them. A name, not an index, because an
# index in a report is a number somebody then has to go and look up.
WHERE = {
    0: "nowhere (idle)",
    1: "platform_poll: watchdog", 2: "platform_poll: usb_retry",
    3: "platform_poll: bridge", 4: "platform_poll: ota",
    5: "platform_poll: master knob (ADC)",
    10: "main loop: top", 11: "main loop: keys", 12: "main loop: buttons",
    13: "ui_pump (MIDI + encoders)", 14: "main loop: LEDs",
    15: "draw_keys (the key row)", 16: "ui_draw (a full repaint)",
    17: "ui_tick (the 20 Hz live part)", 18: "settings_save",
    20: "lcd_sync: the yield hook", 21: "lcd_sync: fm1_lcd_wait (SPI spin)",
    22: "lcd: between transfers", 23: "cv_begin (clearing the canvas)",
    30: "flash: sector erase", 31: "flash: page program",
    32: "flash: read", 33: "flash: JEDEC id",
}
WHERE_I = {
    0: "not in a render",
    1: "audio ISR: clearing rbuf", 2: "audio ISR: the engine",
    3: "audio ISR: handing core 1 its job", 4: "audio ISR: WAITING FOR CORE 1",
    5: "audio ISR: master/clip/shift", 6: "audio ISR: tail",
}


def parse_tele(b):
    if len(b) < TELE_LEN_REV4:
        raise SystemExit("telemetry frame is %d bytes, this host wants %d -- "
                         "older firmware?" % (len(b), TELE_LEN_REV4))
    t = {"rev": b[0]}
    fields = TELE_FIELDS
    if len(b) >= TELE_LEN_REV5:
        fields = fields + TELE_FIELDS_R5
    if len(b) >= TELE_LEN_REV6:
        fields = fields + TELE_FIELDS_R6
    for name, off, width in fields:
        t[name] = int.from_bytes(b[off:off + width], "little")
    # rev 7: the modulator readings, keyed by name so a caller asks for
    # "LFO2" rather than for an offset.
    if len(b) >= TELE_LEN_REV7:
        t["mods"] = {name: s8(b[off]) for name, off in TELE_MODS}
    # rev 8: the FLOAT bench loop. The chip has an FPU -- it was switched
    # off by a missing compiler flag rather than absent -- and this is the
    # only number that says whether that is worth anything.
    if len(b) >= TELE_LEN_REV8:
        t["fpu_mips_x10"] = int.from_bytes(b[169:171], "little")
    # rev 9: the program change path. Two measurements and a diagnosis.
    #
    # pc_arrive_* says where a program change landed relative to the bar
    # line; pc_commit_lag says where the COMMIT landed. The pair is the whole
    # point -- the second should hold still however much the first moves,
    # which is the claim quantised commit makes and the thing nobody can hear
    # going wrong by a few milliseconds.
    #
    # The commit's own bar phase is not in the frame because it is zero by
    # construction: the firmware commits inside the pulse handler.
    #
    # `synced` is the field to read first when the feature "doesn't work".
    # Clear, with patches landing instantly, means the device is getting no
    # usable clock -- on the rig, almost always Sync left unticked for its
    # port in the DAW -- and not that any of this is broken.
    if len(b) >= TELE_LEN:
        f = b[185]
        t["pc_commits"] = int.from_bytes(b[171:175], "little")
        t["pc_last"] = b[175]
        t["pc_arrive_phase"] = b[176]
        t["pc_arrive_lag"] = int.from_bytes(b[177:181], "little")
        t["pc_commit_lag"] = int.from_bytes(b[181:185], "little")
        t["xport_running"] = bool(f & 1)
        t["xport_synced"] = bool(f & 2)
        t["xport_armed"] = bool(f & 4)
        t["pc_staged"] = bool(f & 8)
    return t


def pct_x10(ticks, frames, t):
    """Load as tenths of a percent of the block's own time budget.

    n frames take n/fs seconds and the counter runs at ticks_per_us * 1e6 Hz,
    so percent = 100 * ticks * fs / (n * rate). ui_draw_load in ui.c does the
    same division as ticks * 441 / (2400 * n), which is this expression with
    44100 and 24 substituted and then reduced -- so the whole-number part of
    what prints here is the number on the instrument's own screen, not a
    second opinion about it. Integer throughout, for the same reason the
    firmware is: so the two cannot round apart.
    """
    rate = t["ticks_per_us"] * 1000000
    if not frames or not rate:
        return None
    return 1000 * ticks * t["fs"] // (frames * rate)


def ms_x1000(ticks, t):
    """Ticks as microseconds, which is ticks / 24 and wants no rounding."""
    return ticks * 1000 // t["ticks_per_us"] if t["ticks_per_us"] else 0


def fmt_x10(v, unit=""):
    return "--" if v is None else "%d.%d%s" % (v // 10, v % 10, unit)


def fmt_ms(ticks, t):
    us = ms_x1000(ticks, t) // 1000
    return "%d.%03d" % (us // 1000, us % 1000)


def bench_table(t, bench_names=None):
    """The figures, as a human reads them. Every line says its own units."""
    n = t["load_frames"] or 1
    pn = t["load_peak_frames"] or n
    rate = t["ticks_per_us"] * 1000000
    budget = n * rate // t["fs"] if t["fs"] else 0
    lvl = t["bench_level"]
    name = (bench_names[lvl] if bench_names and lvl < len(bench_names)
            else "level %d" % lvl)

    out = []
    # Uptime is the one figure already in milliseconds -- fm1_ms, off TIMER5 --
    # so it is the one that does not go through the tick conversion. It is in
    # the frame to answer "is this still the run I cleared the peaks in", which
    # a reboot mid-measurement would otherwise hide.
    out.append("  telemetry rev %d   up %d.%03d s   %d blocks since the last clear"
               % (t["rev"], t["uptime_ms"] // 1000, t["uptime_ms"] % 1000,
                  t["load_blocks"]))
    # The FX pipeline's two flags, and the difference between them is the
    # whole point: "on" means the rack really did run on core 1 and the
    # instrument really is 5.804 ms later; "ASKED, NOT LIVE" means it fell
    # back and there is no added latency at all.
    pipe = ""
    if "pipe" in t:
        pipe = ("   FX pipe %s"
                % ("on (+5.804 ms)" if t["pipe"] and t["pipe_live"]
                   else "ASKED, NOT LIVE" if t["pipe"] else "off"))
    out.append("  bench patch %s   %d voices (%d here / %d offered)   "
               "core1 %s (%08X)%s%s"
               % (name, t["voices"], t["split"], t["voices"] - t["split"],
                  CPU1.get(t["cpu1"], "state %d" % t["cpu1"]), t["c1_trace"],
                  pipe, "   EDITED" if t["dirty"] else ""))
    out.append("")
    out.append("  audio block            ticks     of budget")
    out.append("    last               %8d       %6s %%"
               % (t["load_ticks"], fmt_x10(pct_x10(t["load_ticks"], n, t))))
    out.append("    peak               %8d       %6s %%"
               % (t["load_peak"], fmt_x10(pct_x10(t["load_peak"], pn, t))))
    out.append("    budget (%d frames at %d Hz)  %d ticks = %s ms"
               % (n, t["fs"], budget, fmt_ms(budget, t)))
    out.append("")
    out.append("  main loop              ticks       ms")
    out.append("    worst MIDI gap     %8d   %8s" % (t["midi_gap_peak"],
                                                     fmt_ms(t["midi_gap_peak"], t)))
    out.append("    worst paint        %8d   %8s" % (t["paint_peak"],
                                                     fmt_ms(t["paint_peak"], t)))
    # What this very command cost, measured on the device. bridge_service runs
    # between two midi_service calls, so a telemetry request widens the next
    # MIDI gap by about this much -- which is why it is printed next to it
    # rather than described as negligible somewhere in a comment.
    out.append("    this command       %8d   %8s   (so polling fast inflates"
               " the gap above)" % (t["tele_ticks"], fmt_ms(t["tele_ticks"], t)))
    out.append("")
    out.append(midi_block(t))
    out.append("")
    out.append(pc_block(t))
    out.append("")
    out.append(sched_block(t))
    out.append("")
    out.append("  measured CPU: mixed loop %s MIPS, ALU loop %s MIPS "
               "(integer, no clock assumed)"
               % (fmt_x10(t["mips_x10"]), fmt_x10(t["alu_mips_x10"])))
    if "fpu_mips_x10" in t:
        out.append("  hardware FLOAT: %s MIPS on the same dependency chain, "
                   "8 ops a pass" % fmt_x10(t["fpu_mips_x10"]))
    return "\n".join(out)


def pc_block(t):
    """The program change path, and the two numbers the rig asked for.

    THE WHOLE TABLE IS ONE COMPARISON. The arrival figure is where the DAW
    actually got the message out -- jittery by design, because ClyphX sends
    from a Remote Script on Live's main thread. The commit figure is where
    the patch landed. If quantised commit works, the first wanders over tens
    of milliseconds and the second does not move at all.

    SYNC IS PRINTED FIRST AND IN WORDS when it is missing, because that is
    the failure this tool will be opened for. No clock means no bar line,
    which the firmware handles by committing immediately -- correct, silent,
    and indistinguishable from "the feature is broken" unless something says
    so out loud.
    """
    if "pc_commits" not in t:
        return "  program change: not reported (firmware older than telemetry rev 9)"

    out = ["  program change        value     note"]

    if not t["xport_running"]:
        sync = "transport stopped -- commits land immediately"
    elif not t["xport_synced"]:
        sync = ("NO BAR LINE: clock but no Start/SPP -- commits land "
                "immediately. Tick Sync for this port in the DAW.")
    else:
        sync = "clock running and synced: boundaries are real"
    out.append("    sync               %8s   %s"
               % ("ok" if t["xport_synced"] else "NO", sync))

    pending = ("staged, waiting for the boundary" if t["pc_staged"]
               else "armed, nothing staged yet" if t["xport_armed"]
               else "idle")
    out.append("    pending            %8s   %s"
               % ("yes" if t["pc_staged"] or t["xport_armed"] else "no", pending))
    out.append("    commits            %8d   since the last clear"
               % t["pc_commits"])
    out.append("    last program       %8d   slot asked for" % t["pc_last"])

    # The pair. Arrival is quoted as pulses-into-the-bar PLUS the lag past
    # that pulse, because at 24 ppqn a pulse is most of the answer and the
    # lag is the part that moves.
    out.append("    arrived            %8s   pulses into the bar + ms"
               % ("%d+%s" % (t["pc_arrive_phase"],
                             fmt_ms(t["pc_arrive_lag"], t))))
    out.append("    commit lag         %8s   ms past the pulse that fired it"
               % fmt_ms(t["pc_commit_lag"], t))
    return "\n".join(out)


def midi_block(t):
    """THE INPUT PATH: what arrived, what was applied, and how it failed.

    The whole point of these is that LOST and LATE are different faults and
    print as different lines. A reading is only meaningful over a window, so
    everything here is since the last --clear.
    """
    if "midi_rx" not in t:
        return "  MIDI input: not reported (firmware older than telemetry rev 2)"

    rx, proc = t["midi_rx"], t["midi_proc"]
    drop, held = t["midi_drop"], t["midi_held"]
    burst, peak = t["midi_burst_peak"], t["midi_svc_peak"]
    out = ["  MIDI input            count     note"]
    out.append("    received         %8d   events accepted into the ring" % rx)
    out.append("    processed        %8d   handed to the engine%s"
               % (proc, "" if proc == rx else "   (%+d outstanding)" % (rx - proc)))
    # DROPPED is data gone. Given EP1_ROOM it should be zero; if it is not,
    # a producer is bypassing the room guard and that is the headline.
    out.append("    DROPPED          %8d   %s"
               % (drop, "ring full -- EVENTS LOST" if drop
                  else "none (the EP1 room guard makes this unreachable)"))
    # HELD is data late. This is the one a DAW's dense lane actually hits.
    out.append("    held (NAKed)     %8d   %s"
               % (held, "host back-pressured -- events arrive LATE AND BUNCHED"
                  if held else "none -- the host was never back-pressured"))
    out.append("    ring high-water  %8d   of %d slots" % (t["midi_hw"], t["midi_q"]))
    out.append("    worst drain      %8d   ticks = %s ms, over %d event%s"
               % (peak, fmt_ms(peak, t), burst, "" if burst == 1 else "s"))
    # Cost per event, divided here rather than on the device, and only when
    # there is something to divide. This is the figure that says whether a
    # slow drain is expensive WORK or merely a main loop busy elsewhere.
    if burst:
        out.append("    per event        %8s   us at the worst burst"
                   % ("%d.%02d" % (ms_x1000(peak, t) // burst // 1000,
                                   ms_x1000(peak, t) // burst % 1000 // 10)))
    return "\n".join(out)


def sched_block(t):
    """THE SCHEDULE: what the render competes with, and whether it ever lost.

    LATE BLOCKS is the headline and everything else explains it. The rest are
    deliberately printed as raw ticks beside their microseconds, because the
    only clock this firmware can honestly name is the 24 MHz crystal -- the
    same argument the load figures are built on.
    """
    if "late_blocks" not in t:
        return "  schedule: not reported (firmware older than telemetry rev 3)"

    rate = t["ticks_per_us"] * 1000000
    n = t["load_frames"] or 1
    budget = n * rate // t["fs"] if t["fs"] else 0
    blocks = t["load_blocks"]
    late = t["late_blocks"]

    def row(label, ticks, note, us=True):
        return ("    %-17s %7d %8s   %s"
                % (label, ticks,
                   ms_x1000(ticks, t) // 1000 if us else "", note))

    out = ["  schedule              ticks       us   note"]
    # THE ONE THAT MATTERS. Any non-zero reading is audio that went out of the
    # codec before it was written -- a dropout, not a risk of one.
    out.append(row("LATE BLOCKS", late,
                   "the DMA overtook the fill, in %d block%s"
                   % (blocks, "" if blocks == 1 else "s") if late
                   else "none in %d blocks -- the fill always won" % blocks,
                   us=False))
    # The price of whatever outranks the audio ISR, measured from the moment a
    # 10 kHz tick saw the half-pending flag set. Invert the two priorities and
    # this must fall to zero; if it does not, the swap did not take.
    out.append(row("audio ISR lag", t["isr_entry_lag"],
                   "worst wait to start once a half was free"))
    out.append(row("10 kHz tick", t["t5_peak"],
                   "worst single tick (the LED glow spins in here)"))
    # An UPPER bound, and said to be one: it charges every nested tick the
    # worst tick's duration. If even this bound is small the timer is not the
    # problem; if it is large it is the first thing to cut.
    taken = t["t5_in_audio"]
    share = ("%d.%d %%" % (1000 * t["t5_peak"] * taken // (blocks * budget) // 10,
                           1000 * t["t5_peak"] * taken // (blocks * budget) % 10)
             if blocks and budget else "--")
    out.append(row("... in a render", taken,
                   "ticks nested in a render; <= %s of a block" % share,
                   us=False))
    # The panel's side of the same bargain. The key matrix is scanned one
    # column per tick and its debounce is counted in SCAN FRAMES (11 ticks),
    # not milliseconds -- so this number is the panel's response time, and it
    # is what a priority change would spend.
    gap_us = ms_x1000(t["t5_gap_peak"], t) // 1000
    out.append(row("worst tick gap", t["t5_gap_peak"],
                   "nominal 100 us -- the panel was never starved"
                   if gap_us < 200 else
                   "the key matrix stood still this long (debounce is "
                   "counted in 11-tick frames)"))
    out.append(row("core 1 wait", t["c1_wait_max"],
                   "longest core 0 waited for the split"))
    out.append(row("UAC missed", t["uac_missed"],
                   "IN tokens found no packet queued -- the USB recording "
                   "has gaps" if t["uac_missed"] else
                   "none -- the USB-audio endpoint was fed every frame",
                   us=False))
    if "gap_big" in t:
        out.append("")
        out.append("  the gap's witness")
        out.append(row("gaps over 1 ms", t["gap_big"],
                       "none -- nothing held the tick up" if not t["gap_big"]
                       else "times the 10 kHz tick went over a millisecond late",
                       us=False))
        if t["gap_big"]:
            out.append(row("  the last one", t["gap_last"], "ticks"))
            out.append("    main loop was in   %s" %
                       WHERE.get(t["gap_where"], "crumb %d" % t["gap_where"]))
            out.append("    and the audio ISR  %s" %
                       WHERE_I.get(t["gap_wisr"], "crumb %d" % t["gap_wisr"]))
            out.append("    at uptime          %d.%03d s"
                       % (t["gap_at_ms"] // 1000, t["gap_at_ms"] % 1000))
        out.append(row("LCD SPI timeouts", t["lcd_timeouts"],
                       "fm1_lcd_wait gave up on the panel (4e6 spins each)"
                       if t["lcd_timeouts"] else "none", us=False))
        out.append(row("P33 timeouts", t["p33_timeouts"],
                       "a power-domain register access gave up"
                       if t["p33_timeouts"] else "none", us=False))
        out.append(row("core 1 bad jobs", t["c1_bad"],
                       "core 1 read a job it would not run"
                       if t["c1_bad"] else "none", us=False))
    if "mods" in t:
        # One line, not eleven rows: these move, so what a reader wants is
        # the shape of the whole set at a glance and whether anything is
        # alive at all -- not eleven labelled numbers to scan down.
        out.append("")
        out.append("  modulators (-128..127, source value before any slot)")
        for group in (("LFO1", "LFO2", "LFO3", "LFO4"),
                      ("EN1", "EN2", "EN3", "EN4"),
                      ("VCA1", "VCA2", "VCA3")):
            cells = "  ".join("%-5s %4d" % (k, t["mods"][k]) for k in group)
            out.append("    " + cells)
    if "saves" in t:
        out.append(row("output quiet for", t["quiet_ms"],
                       "ms since the output fell under the floor"
                       if t["quiet_ms"] else
                       "ms: something is sounding -- saving is by hand, so "
                       "this gates nothing; it is the evidence a "
                       "silence-gated save could never have fired",
                       us=False))
        out.append(row("settings saves", t["saves"],
                       "writes of the patch to flash since the clear"
                       if t["saves"] else "none", us=False))
        if t["saves"]:
            out.append("    sector erase       %d us   INTERRUPTS OFF THROUGHOUT"
                       % t["erase_us"])
            out.append("    page programs      %d us   (also interrupts off)"
                       % t["prog_us"])
            out.append("    the whole save     %d ticks = %d us"
                       % (t["save_ticks"],
                          ms_x1000(t["save_ticks"], t) // 1000))
    return "\n".join(out)


def bench_row(t):
    """One line, for watching a peak settle."""
    n = t["load_frames"] or 1
    pn = t["load_peak_frames"] or n
    # rx/proc and the two failure counts ride along, because the thing being
    # watched during a dense automation lane is whether they diverge.
    midi = ""
    if "midi_rx" in t:
        midi = ("   rx %6d  proc %6d  drop %d  held %d  hw %d/%d"
                % (t["midi_rx"], t["midi_proc"], t["midi_drop"],
                   t["midi_held"], t["midi_hw"], t["midi_q"]))
    # LATE first after the load, because it is the only field here that is a
    # fault rather than a measurement: a watch loop where it starts moving has
    # found the dropout live.
    late = "   late %d" % t["late_blocks"] if "late_blocks" in t else ""
    return ("  %7d blk   now %6s%%   peak %6s%%%s   gap %8s ms   "
            "paint %8s ms%s"
            % (t["load_blocks"],
               fmt_x10(pct_x10(t["load_ticks"], n, t)),
               fmt_x10(pct_x10(t["load_peak"], pn, t)), late,
               fmt_ms(t["midi_gap_peak"], t), fmt_ms(t["paint_peak"], t), midi))


def bench(br, clear, watching, interval):
    """CLEAR, PLAY, READ -- in that order, which is the only honest one.

    The clear is folded into the first read rather than sent as a frame of its
    own, so the window starts at a point the device chose and reported, not at
    whenever a second round trip happened to land.
    """
    names = load_bench_names()
    t = br.telemetry(clear=clear)
    if clear:
        print("  peaks zeroed -- what follows is the window that starts now")
    print(bench_table(t, names))
    if not watching:
        return
    print("\n  watching every %.1f s -- play, turn a knob, Ctrl-C to stop"
          % interval)
    try:
        while True:
            time.sleep(interval)
            # NEVER clearing in the loop: the point of watching is to see a
            # peak stop moving, and a peak cleared every tick is a peak that
            # only ever reports the last second.
            print(bench_row(br.telemetry(clear=False)))
    except KeyboardInterrupt:
        print("\n  final:")
        print(bench_table(br.telemetry(clear=False), names))


def load_bench_names():
    """The built-in load tests' names, from the firmware's own table.

    Same stop-gap as load_names: read FM1_BENCH_NAME out of the header rather
    than keeping a copy here that goes stale the first time a level is added
    and then mislabels every level after it.
    """
    import os
    import re
    d = os.path.dirname(os.path.abspath(__file__))
    for rel in ("../firmware/firmware/src/fm1_pages.h",
                "../dsp/engine/fm1_pages.h"):
        try:
            src = open(os.path.join(d, rel), encoding="utf-8",
                       errors="replace").read()
        except OSError:
            continue
        m = re.search(r"FM1_BENCH_NAME\s*\[[^\]]*\]\s*=\s*\{(.*?)\}", src, re.S)
        if m:
            return re.findall(r'"([^"]*)"', m.group(1))
    return None


def desc_selftest():
    """The descriptor parser, against a stream built the way bridge.c builds
    one -- no device needed.

    It proves three things the wire depends on and nothing about the
    instrument: that the records survive pack7/unpack7, that a record
    STRADDLING a frame boundary reassembles (the firmware packs them end to
    end and lets them split, so this is not hypothetical), and that a record
    type this tool has never heard of is skipped by its length rather than
    derailing the parse.
    """
    def nm(s):
        return bytes([len(s)]) + s.encode()

    def block(i, flags, per, ninst, nctl, name):
        p = bytes([i, flags, per, ninst, nctl]) + nm(name)
        return bytes([D_BLOCK, len(p)]) + p

    def ctrl(i, inst, c, mx, df, kind, flags, off, name):
        p = (bytes([i, inst, c, mx, df, kind, flags, off & 0xFF, off >> 8])
             + nm(name))
        return bytes([D_CTRL, len(p)]) + p

    def field(off, ln, name):
        p = bytes([off & 0xFF, off >> 8, ln & 0xFF, ln >> 8]) + nm(name)
        return bytes([D_FIELD, len(p)]) + p

    stream = (field(0, 1, "magic") + field(7, 186, "p") + field(193, 308, "g")
              + block(5, 0, 0, 4, 25, "FX")
              + ctrl(5, 0, 0, 9, 0, 12, 0, 193, "FX1 TYPE")
              + ctrl(5, 0, 9, 127, 127, 4, CF_DYNAMIC, 202, "MIX")
              + ctrl(5, 0, 11, 127, 64, 32, CF_DYNAMIC, 204, "DECAY")
              + ctrl(5, 0, 14, 127, 64, 0, CF_DYNAMIC | CF_INERT, 207, "----")
              # A record type from a hypothetical newer instrument, sitting
              # between two this one does know. If the length is not honoured
              # the parse derails here and the block below goes missing.
              + bytes([0x7F, 5]) + b"future"[:5]
              + block(9, 0, 0, 32, 4, "MD"))

    # Split exactly the way the firmware does: BR_CHUNK raw bytes a frame,
    # packed, with records free to straddle the boundary. Reassembled from
    # the payloads, which is what Bridge.describe does with the real thing.
    frames = [pack7(stream[i:i + CHUNK]) for i in range(0, len(stream), CHUNK)]
    nframes = len(frames)
    back = b"".join(unpack7(f) for f in frames)[:len(stream)]
    assert back == stream, "a descriptor stream did not survive the packing"

    blocks, controls, fields, sets, vsets = parse_desc(back)
    assert set(blocks) == {5, 9}, blocks
    assert blocks[5]["name"] == "FX" and blocks[5]["nctl"] == 25
    assert blocks[9]["name"] == "MD" and blocks[9]["ninst"] == 32
    assert len(controls) == 4
    assert controls[1]["name"] == "MIX" and controls[1]["flags"] & CF_DYNAMIC
    assert controls[3]["flags"] & CF_INERT and controls[3]["name"] == "----"
    assert set(fields) == {"magic", "p", "g"}, fields
    assert fields["g"]["off"] == 193 and fields["g"]["len"] == 308
    # A control's offset lands inside the field it belongs to, which is the
    # join a host makes between a 45 CHANGE byte and a triple.
    for c in controls:
        assert 193 <= c["off"] < 193 + 308, c
    # K_RVSEC is the reverb's decay-as-a-time, and the only reason the FX
    # slots need a dynamic kind at all: FM1_GDEF calls that byte K_NUM.
    assert kind_name(controls[2]["kind"]) == "RVSEC", kind_name(controls[2]["kind"])
    assert kind_name(200) == "kind 200"

    # A record straddling the boundary, which the sizes above do not reach.
    big = ctrl(0, 0, 0, 127, 64, 0, 0, 7, "SUSTAIN") * 40
    split = [pack7(big[i:i + CHUNK]) for i in range(0, len(big), CHUNK)]
    rebuilt = b"".join(unpack7(f) for f in split)[:len(big)]
    assert len(split) > 1 and len(big) % CHUNK, "the split case did not split"
    assert len(parse_desc(rebuilt)[1]) == 40, "a split record was lost"

    # --- the label sets ----------------------------------------------------
    # The two halves of the append-only rule, exercised rather than asserted
    # in prose: a record type this tool's predecessor never saw (04 ESET),
    # and a byte appended after a name in a record it did. The control
    # records above carry NO set byte -- they are built exactly as the older
    # firmware built them -- and parse back with set 0, which is the claim
    # that an old instrument still reads.
    assert all(c["set"] == 0 for c in controls), (
        "a record with no set byte should report no set")

    def eset(i, flags, total, first, names):
        p = bytes([i, flags, total, first, len(names)])
        for n in names:
            p += nm(n)
        return bytes([D_ESET, len(p)]) + p

    def ctrl_s(i, inst, c, mx, df, kind, flags, off, name, st):
        p = (bytes([i, inst, c, mx, df, kind, flags, off & 0xFF, off >> 8])
             + nm(name) + bytes([st]))
        return bytes([D_CTRL, len(p)]) + p

    def ctrl_v(i, inst, c, mx, df, kind, flags, off, name, st, vt):
        p = (bytes([i, inst, c, mx, df, kind, flags, off & 0xFF, off >> 8])
             + nm(name) + bytes([st, vt]))
        return bytes([D_CTRL, len(p)]) + p

    # A set delivered in TWO records, which is what a long one does: the LEN
    # byte caps a record at 255 and FM1_SHAPE_NAME is 48 names of up to 15
    # characters. `first` is what joins the pieces.
    lab = (eset(5, 0, 4, 0, ["OFF", "CHORUS"])
           + eset(5, 0, 4, 2, ["FOLD", "DRIVE"])
           + eset(14, EF_DYNAMIC, 3, 0, ["---", "V1 PITCH", "FX1 DECAY"])
           + ctrl_s(5, 0, 0, 3, 0, 12, 0, 193, "FX1 TYPE", 5)
           + ctrl_s(9, 0, 1, 2, 0, 24, 0, 372, "TARGET", 14))
    _, lc, _, ls, _lv = parse_desc(lab)
    assert set(ls) == {5, 14}, ls
    assert ls[5]["total"] == 4 and len(ls[5]["names"]) == 4, ls[5]
    assert ls[5]["names"][3] == "DRIVE", ls[5]
    assert ls[14]["flags"] & EF_DYNAMIC
    assert lc[0]["set"] == 5 and lc[1]["set"] == 14
    # And the join the plugin makes: a value, through its control's set, to
    # a word. This is the whole point of the record type.
    assert member_name(ls, lc[0], 1) == "CHORUS"
    assert member_name(ls, lc[1], 2) == "FX1 DECAY"
    assert member_name(ls, lc[0], 9) is None, "a value past the set has no name"
    assert member_name(ls, controls[0], 0) is None, "set 0 names nothing"
    # A CONTINUOUS SET, which is the delay's SPREAD: 128 members, one per
    # knob position, spelled as fractions. The point of the case is that it
    # needs NO new lookup -- member index is the value, so the same
    # member_name() that serves a plain enumeration serves this, and the
    # flag exists only to tell a host to draw a knob instead of a list.
    sp = b""
    frac = ["1/1", "~7/8", "3/4", "~5/8", "1/2"]
    for lo in range(0, 128, 32):
        sp += eset(7, EF_CONT, 128, lo,
                   [frac[(lo + k) % len(frac)] for k in range(32)])
    sp += ctrl_s(5, 0, 4, 127, 64, 18, 0, 197, "SPREAD", 7)
    _, cc, _, cs, _ = parse_desc(sp)
    assert cs[7]["flags"] & EF_CONT, cs[7]["flags"]
    assert cs[7]["total"] == 128 and len(cs[7]["names"]) == 128, cs[7]["total"]
    assert not (cs[7]["flags"] & EF_BANDED), "continuous is not banded"
    # The join, by index, with no banded breakpoint walk in sight.
    assert member_name(cs, cc[0], 0) == "1/1", member_name(cs, cc[0], 0)
    assert member_name(cs, cc[0], 2) == "3/4", member_name(cs, cc[0], 2)
    # And it satisfies the max + 1 rule the generic check applies, which is
    # why that check needed no exemption for it the way banded did.
    assert cs[7]["total"] == cc[0]["max"] + 1
    print("    a continuous set: 128 members over %d records, resolved by "
          "index, max + 1 holds" % 4)

    print("    label sets: %d sets reassembled from %d records, a value "
          "resolved to a word" % (len(ls), 3))

    # --- the value sets ----------------------------------------------------
    # The append-only rule, a THIRD time and one byte further on: `05` VSET
    # is a record type neither of this tool's predecessors saw, and the value
    # reference is a byte appended after the LABEL reference, which was
    # itself appended after the name. The records above carry neither, and
    # parse back reporting none -- the claim that an instrument built before
    # any of this is still readable.
    assert all(c["vset"] == 0 for c in controls), (
        "a record with no value byte should report no value set")
    assert all(c["vset"] == 0 for c in lc), (
        "a record with a label byte and no value byte should report none")

    def vset(i, flags, kind, dec, fmt, total, first, unit, vals):
        w, signed = fmt & 0x0F, bool(fmt & 0x80)
        p = bytes([i, flags, kind, dec, fmt, total, first, len(vals)]) + nm(unit)
        for x in vals:
            p += int(x).to_bytes(w, "little", signed=signed)
        return bytes([D_VSET, len(p)]) + p

    # Four numbers of a 0..3 control, split across two records, in
    # milli-hertz with dec 3 -- K_HZ's own shape. Plus a SIGNED set with a
    # three-byte field, which is what catches a decoder that forgot either.
    val = (vset(5, VF_INTERP, 7, 3, 4, 4, 0, "Hz", [12956, 13730])
           + vset(5, VF_INTERP, 7, 3, 4, 4, 2, "Hz", [14549, 19889344])
           + vset(9, VF_DYNAMIC, 32, 2, 0x82, 3, 0, "s", [-110, 0, 5488])
           + ctrl_v(0, 0, 10, 3, 2, 7, 0, 17, "F1 CUT", 0, 5)
           + ctrl_v(5, 0, 11, 2, 1, 32, CF_DYNAMIC, 204, "DECAY", 0, 9))
    _, vc, _, _, vs = parse_desc(val)
    assert set(vs) == {5, 9}, vs
    assert vs[5]["total"] == 4 and len(vs[5]["values"]) == 4, vs[5]
    assert vs[5]["values"][3] == 19889344, vs[5]
    assert vs[5]["unit"] == "Hz" and vs[5]["dec"] == 3
    assert vs[9]["values"][0] == -110, "a signed field did not sign-extend"
    assert vs[9]["flags"] & VF_DYNAMIC
    assert vc[0]["vset"] == 5 and vc[1]["vset"] == 9
    # THE JOIN A PLUGIN MAKES: a 0..127 position, through its control's value
    # set, to a number in a unit. This is what the record type is for.
    assert value_raw(vs, vc[0], 1) == 13730
    assert value_text(vs, vc[0], 3) == "19889.344Hz"
    assert value_text(vs, vc[1], 2) == "54.88s"
    # And the fine layer, which is one declared rule: halfway between two
    # published numbers is halfway in the set's own unit.
    assert value_raw(vs, vc[0], 0, 128) == 12956 + (13730 - 12956) // 2
    # A set without VF_INTERP ignores the fraction rather than inventing a
    # resolution the instrument does not have.
    assert value_raw(vs, vc[1], 1, 128) == 0
    assert value_raw(vs, vc[0], 9) is None, "a position past the set has none"
    assert value_raw(vs, controls[0], 0) is None, "vset 0 measures nothing"
    print("    value sets: %d sets reassembled from %d records, a position "
          "resolved to %s" % (len(vs), 3, value_text(vs, vc[0], 3)))

    print("  DESCRIPTORS -- %d bytes of synthetic records, %d frames, parsed "
          "back:\n    %d patch fields, %d blocks, %d controls, one unknown "
          "record type skipped"
          % (len(stream), nframes, len(fields), len(blocks), len(controls)))
    print("    and %d records over %d frames with every boundary mid-record"
          % (40, len(split)))
    print("    %d label sets from 3 records -- one split in two and rejoined "
          "by `first` --\n    and FX1 TYPE = 1 resolved to CHORUS; records "
          "with no set byte report none" % len(ls))
    print("    %d value sets from 3 records -- one split, one signed and "
          "three bytes wide --\n    and F1 CUT = 3 resolved to %s, DECAY = 2 "
          "to %s;\n    the fine layer interpolates, a set without it ignores "
          "the fraction\n"
          % (len(vs), value_text(vs, vc[0], 3), value_text(vs, vc[1], 2)))


def selftest():
    """The host side, exercised against the protocol with no device present.

    A telemetry frame is BUILT the way br_telemetry builds it, pushed through
    the same pack7 the wire uses and the same unpack7 the receive path uses,
    then parsed and printed. It proves the offsets, the packing and the
    arithmetic agree end to end; it proves nothing about the instrument.

    THE NUMBERS BELOW ARE INVENTED. They are chosen so the percentages come
    out at values that can be checked by hand: 109088 ticks of a 139319-tick
    budget is 78.3%, and 24000 ticks at 24 MHz is exactly 1.000 ms.
    """
    def w(v, n):
        return int(v).to_bytes(n, "little")

    body = (bytes([9])                          # BR_TELE_REV, the frame's own
            + w(109088, 4) + w(118000, 4)       # last / peak block ticks
            + w(256, 2) + w(256, 2)             # frames, frames at the peak
            + w(1723, 4)                        # blocks since the clear
            + w(24000, 4) + w(62400, 4)         # MIDI gap, paint
            + w(3120, 4)                        # what the last call cost
            + bytes([24]) + w(44100, 4)         # the crystal, the sample rate
            + w(944, 2) + w(2103, 2)            # MIPS in tenths
            + bytes([0, 5, 3, 4, 1])            # bench lvl/n, split, voices, cpu1
            + w(0xC1000002, 4) + w(123456, 4)   # breadcrumb, uptime ms
            + bytes([0])
            # rev 2, the input path. Also invented, also chosen to be
            # checkable: 4000 received and 4000 processed is a path that kept
            # up; 0 dropped beside 37 held is the back-pressure case, which is
            # the reading this tool exists to tell apart from the lost case.
            # 7200 ticks at 24 MHz is 300 us, and over 16 events that is
            # 18.75 us each -- a figure the printed line can be checked against.
            + w(4000, 4) + w(4000, 4)           # received, processed
            + w(0, 4) + w(37, 4)                # dropped (none), held (NAKed)
            + w(7200, 4) + w(16, 2)             # worst drain, events in it
            + bytes([19, 64])                   # ring high-water, of MQ
            # rev 3, the schedule. Invented and checkable in the same way:
            # 144 ticks is 6 us, which is about one tail of a 10 kHz tick and
            # is what the inverted priority costs audio at the start of a
            # block; 2520 ticks is 105 us, a tick gap of the nominal 100 plus
            # jitter, i.e. a panel that was never starved. 99934 nested ticks
            # over 1723 blocks is 58 a block, and charging each the worst tick
            # of 150 gives 8700 of a 139319-tick budget -- 6.2 %, which is the
            # "about 4%" claim with every nested tick charged the worst one.
            # ONE late block in 1723 is a dropout that actually happened.
            + w(1, 4) + w(144, 4)               # late blocks, audio ISR lag
            + w(150, 4) + w(99934, 4)           # worst tick, ticks in a render
            + w(2520, 4) + w(9600, 4)           # worst tick gap, core 1 wait
            + w(0, 4)                           # UAC: the endpoint was fed
            # rev 4: asked for AND live, which is the pair that says the
            # 5.804 ms is actually being paid.
            + bytes([1, 1])
            # rev 5: the gap's witness. One gap past a millisecond, 421706
            # ticks of it -- the owner's reading, 17.571 ms -- with the main
            # loop in ui_draw and the audio ISR waiting on core 1. That pair
            # is the whole point of the rev: either crumb alone would be a
            # guess, and this one reads as "a repaint, inside a render".
            + w(1, 4) + w(421706, 4)            # gaps over 1 ms, the last one
            + w(16, 4) + w(4, 4)                # ui_draw; waiting for core 1
            + w(123450, 4)                      # when, uptime ms
            + w(0, 4) + w(0, 4) + w(0, 4)       # lcd / p33 / core 1 timeouts
            # rev 6: one save, and the sector erase that is most of it.
            # 17520 us of a 17930 us call is the shape the hardware gives:
            # the erase is one unsplittable operation and the nine page
            # programs after it are the rest.
            + w(1, 4) + w(17520, 4)             # saves, the erase
            + w(380, 4) + w(430320, 4)          # the programs, the whole call
            + w(0, 4)                           # ... and the output was NOT quiet
            # rev 7: eleven modulator readings, signed, source order --
            # LFO1..4, EN1..4, VCA1..3 (TELE_MODS). Distinct values, and
            # one of each sign, because the bug this guards against is a
            # byte read at the wrong offset and equal values would hide it.
            # 0xC0 is -64 through s8(), which is what makes the signedness
            # part of the test rather than an assumption.
            + bytes([10, 0xC0, 30, 0xA0])       # LFO1..4
            + bytes([127, 64, 0, 1])            # EN1..4
            + bytes([100, 0, 0xFF])             # VCA1..3
            # rev 8: the FLOAT bench, in tenths of a MIPS. 1268 is the
            # 126.8 the owner's FM-1_971 actually reports.
            + w(1268, 2)
            # rev 9: the program change path, and the numbers are chosen so
            # the claim they exist to prove is legible in the fixture itself.
            #
            # The program arrived 61 pulses into the bar and 300 ticks past
            # that pulse -- 12.5 us, deep inside a bar, nowhere near a
            # boundary. The COMMIT then cost 48 ticks, 2 us, measured from
            # the pulse that fired it. That is the whole argument on one
            # line: arrival is wherever the DAW felt like, the commit is two
            # microseconds off a pulse.
            #
            # Flags 0x0B = running | synced | staged, and NOT armed: a patch
            # has been received and is held, which is the state between
            # LOAD_END and the boundary.
            + w(7, 4) + bytes([42, 61])         # commits, last program, phase
            + w(300, 4) + w(48, 4)              # arrival lag, commit lag
            + bytes([0x0B]))
    assert len(body) == TELE_LEN, len(body)

    wire = pack7(body)                          # exactly what br_send sends
    t = parse_tele(unpack7(wire))
    assert t["load_ticks"] == 109088 and t["fs"] == 44100
    assert t["c1_trace"] == 0xC1000002
    assert t["midi_rx"] == 4000 and t["midi_proc"] == 4000
    assert t["midi_drop"] == 0 and t["midi_held"] == 37
    assert t["midi_hw"] == 19 and t["midi_q"] == 64
    assert t["late_blocks"] == 1
    # THE REV IS WHAT THE FRAME'S LENGTH SAYS, and this fixture has carried
    # every field since rev 5. It asserted 6 while TELE_LEN moved to 7 and
    # then 8, so it had been failing since 2026-11-24 -- unnoticed, because
    # nothing ran it. scripts/check-all.sh runs it now.
    assert t["rev"] == 9, t["rev"]
    # rev 7, by NAME rather than offset, and including both signs: a byte
    # read one position out is the failure this is for, and it is invisible
    # if every modulator reads the same.
    assert t["mods"]["LFO1"] == 10 and t["mods"]["LFO2"] == -64
    assert t["mods"]["EN1"] == 127 and t["mods"]["EN4"] == 1
    assert t["mods"]["VCA1"] == 100 and t["mods"]["VCA3"] == -1
    # rev 8: 126.8 MIPS of hardware float, as tenths.
    assert t["fpu_mips_x10"] == 1268
    # rev 9. The two readings the rig asked for, and the one that explains a
    # feature that looks broken.
    assert t["pc_commits"] == 7 and t["pc_last"] == 42
    assert t["pc_arrive_phase"] == 61 and t["pc_arrive_lag"] == 300
    assert t["pc_commit_lag"] == 48
    assert t["xport_running"] and t["xport_synced"] and t["pc_staged"]
    assert not t["xport_armed"]
    # And the claim stated as arithmetic rather than as a sentence: the
    # program change landed 61 pulses plus 12.5 us into the bar, and the
    # commit landed 2 us off a pulse. 12500 us against 2 us.
    assert ms_x1000(t["pc_arrive_lag"], t) // 1000 == 12
    assert ms_x1000(t["pc_commit_lag"], t) // 1000 == 2
    assert t["erase_us"] == 17520 and t["saves"] == 1
    assert t["pipe"] == 1 and t["pipe_live"] == 1
    assert t["t5_in_audio"] == 99934 and t["uac_missed"] == 0
    # 144 ticks / 24 MHz = 6 us, and 2520 / 24 = 105 us.
    assert ms_x1000(144, t) // 1000 == 6 and ms_x1000(2520, t) // 1000 == 105
    # 7200 ticks / 24 MHz = 300 us, over 16 events = 18.75 us each.
    assert ms_x1000(7200, t) // 16 == 18750
    desc_selftest()
    print("  SELFTEST -- a SYNTHETIC frame, not a device. Invented numbers.")
    print("  %d body bytes -> %d on the wire -> parsed back identical\n"
          % (len(body), len(wire)))
    print(bench_table(t, load_bench_names()))
    print("\n  one watch row from the same frame:")
    print(bench_row(t))


def pick_block(blocks, token):
    """A block by name or by number. Names come from the device, so a block
    added later is selectable the day it ships without this tool changing."""
    try:
        n = int(token, 0)
    except ValueError:
        hits = [b for b in blocks.values() if b["name"].upper() == token.upper()]
        if not hits:
            raise SystemExit("no block called %r. the device has: %s"
                             % (token, ", ".join(b["name"] for b in
                                                 sorted(blocks.values(), key=lambda x: x["id"]))))
        return hits[0]["id"]
    if n not in blocks:
        raise SystemExit("no block %d; the device reports %d" % (n, len(blocks)))
    return n


def describe(br, nfo, block=None, inst=None, full=False):
    """Walk the descriptors and check the walk is an enumeration.

    THE ASSERTIONS ARE THE POINT, not the listing. A host builds its
    parameter list from this, so three things have to hold and are checked
    rather than eyeballed:

      - the block table's own arithmetic, sum(ninst * nctl), matches the
        parameter count INFO reports (voices x params + globals);
      - exactly that many control records arrive;
      - and every (block, instance, control) in them is distinct.

    Together those say the walk reaches every parameter once: no gaps, no
    duplicates. dsp/tests/test_blocks.cc makes the stronger claim on the
    device side -- that each triple lands on its own flat index.

    And the two SET kinds are checked the same way, because a half-arrived
    set is silent: a label set says what a step is CALLED, a value set says
    what it is WORTH, and a host that reads either must find every member
    present and the count equal to the control's `max + 1`.
    """
    blocks, controls, fields, sets, vsets = br.describe(block, inst)
    whole = block is None

    # THE PATCH IMAGE'S OWN SHAPE, reported rather than assumed. A host whose
    # model is the 687-byte image needs this to turn a 45 CHANGE offset back
    # into a control, and the field ORDER was never on the wire before.
    print("\n  patch image, as the device reports it")
    print("  %-8s %-7s %s" % ("field", "offset", "bytes"))
    for k, f in sorted(fields.items(), key=lambda kv: kv[1]["off"]):
        print("  %-8s %-7d %d" % (k, f["off"], f["len"]))
    end = max(f["off"] + f["len"] for f in fields.values())
    if end != nfo["bytes"]:
        raise SystemExit("  the fields end at %d, INFO says the patch is %d"
                         % (end, nfo["bytes"]))
    print("  %d bytes in all, which is what INFO says" % end)

    print("\n  %-8s %-5s %-5s %-5s %-5s %s"
          % ("block", "id", "inst", "ctl", "per", "params"))
    for b in sorted(blocks.values(), key=lambda x: x["id"]):
        print("  %-8s %-5d %-5d %-5d %-5s %d"
              % (b["name"], b["id"], b["ninst"], b["nctl"],
                 b["per"] if b["flags"] & BF_VOICE else "-",
                 b["ninst"] * b["nctl"]))

    advertised = sum(b["ninst"] * b["nctl"] for b in blocks.values())
    expect = nfo["voices"] * nfo["params"] + nfo["globals"]
    seen, at = {}, {}
    for c in controls:
        key = (c["block"], c["inst"], c["ctl"])
        if key in seen:
            raise SystemExit("  (%d,%d,%d) arrived twice -- the walk is not an "
                             "enumeration" % key)
        seen[key] = c
        # The offset has to be an address too: distinct per control, and
        # inside the field it claims to be in. A triple that was stable
        # while its byte offset was guessed would be half an answer.
        if c["off"] in at:
            raise SystemExit("  (%d,%d,%d) and (%d,%d,%d) claim the same patch "
                             "byte %d" % (key + at[c["off"]] + (c["off"],)))
        at[c["off"]] = key
        host = "p" if blocks[c["block"]]["flags"] & BF_VOICE else "g"
        f = fields.get(host)
        if f and not (f["off"] <= c["off"] < f["off"] + f["len"]):
            raise SystemExit("  (%d,%d,%d) says byte %d, outside %s[] (%d..%d)"
                             % (key + (c["off"], host, f["off"],
                                       f["off"] + f["len"] - 1)))

    if whole:
        print("\n  %d blocks advertise %d parameters" % (len(blocks), advertised))
        print("  INFO says %d voices x %d + %d globals = %d"
              % (nfo["voices"], nfo["params"], nfo["globals"], expect))
        if advertised != expect:
            raise SystemExit("  the blocks advertise %d, the instrument holds %d"
                             % (advertised, expect))
        if len(controls) != expect:
            raise SystemExit("  %d control records for %d parameters -- the walk "
                             "has a gap" % (len(controls), expect))
        print("  %d distinct triples, %d records: every parameter reachable, "
              "once" % (len(seen), len(controls)))
        print("  %d distinct patch offsets, all inside p[] or g[]: a CHANGE "
              "byte names a control" % len(at))
        # And the one derived rule the protocol states rather than ships:
        # fine[v][k] mirrors p[v][k], so a voice control's Q8 fraction is at
        # the same distance into fine[] as its coarse byte is into p[].
        if "fine" in fields and "p" in fields:
            v = [c for c in controls
                 if blocks[c["block"]]["flags"] & BF_VOICE]
            lo = min(c["off"] for c in v) - fields["p"]["off"]
            hi = max(c["off"] for c in v) - fields["p"]["off"]
            assert 0 <= lo and hi < fields["fine"]["len"]
            print("  fine[] mirrors p[]: a voice control's fraction is at "
                  "%d + (off - %d)" % (fields["fine"]["off"], fields["p"]["off"]))
    else:
        print("\n  %d control records, %d distinct triples"
              % (len(controls), len(seen)))

    dyn = [c for c in controls if c["flags"] & CF_DYNAMIC]
    if dyn:
        print("  %d of them are DYNAMIC: the label follows the channel's "
              "loaded TYPE" % len(dyn))
        print("  (%d read '----' -- a slot the loaded effect does not use)"
              % sum(1 for c in dyn if c["flags"] & CF_INERT))

    # --- THE LABEL SETS ----------------------------------------------------
    #
    # What a host shows instead of "SOURCE = 4". Checked rather than merely
    # listed, because the two ways a set can be wrong are both silent: a set
    # with holes in it leaves a step unnamed, and a set whose size is not the
    # control's `max + 1` means either the host offers a step the device will
    # clamp away or -- the one this project has already paid for -- members
    # that exist and are named become unreachable. Recurring bug family 12,
    # docs/MEASUREMENTS.md: the matrix SOURCE declared max 5 against eleven named
    # sources and five of them were unselectable for as long as they existed.
    if sets:
        for i, e in sorted(sets.items()):
            miss = [m for m in range(e["total"]) if m not in e["names"]]
            if miss:
                raise SystemExit("  label set %d is missing members %s -- a "
                                 "record was dropped" % (i, miss[:8]))
        # A BANDED SET IS EXEMPT FROM max + 1 AND MUST BE. Its members are
        # ranges of the knob, not values of it: ROOM is four names across
        # 128 steps, by design and by the device's own arithmetic. Applying
        # the enumeration rule to it reports the one thing that cannot be
        # wrong here. What IS worth checking instead is below.
        bad = [(c, sets[c["set"]]) for c in controls
               if c["set"] and c["set"] in sets
               and not (sets[c["set"]]["flags"] & EF_BANDED)
               and sets[c["set"]]["total"] != c["max"] + 1]
        if bad:
            c, e = bad[0]
            raise SystemExit(
                "  (%d,%d,%d) %s has max %d -- %d steps -- but its label set "
                "holds %d names. A max that lags its name table makes the "
                "extra members unreachable."
                % (c["block"], c["inst"], c["ctl"], c["name"], c["max"],
                   c["max"] + 1, e["total"]))
        # A CONTINUOUS SET MUST COVER THE KNOB, every value, no gaps. Its
        # whole contract is that member i labels value i, so a missing
        # member is a value the host can only draw as a bare number -- the
        # exact complaint SPREAD existed to answer. The generic max + 1
        # check above already catches a short set; this catches a set that
        # is the right LENGTH with a hole in it.
        for i, e in sorted(sets.items()):
            if not (e["flags"] & EF_CONT):
                continue
            gaps = [v for v in range(e["total"]) if v not in e["names"]]
            if gaps or e["total"] != 128:
                raise SystemExit(
                    "  label set %d is continuous but holds %d members with "
                    "%d missing (%s) -- a continuous set labels every one of "
                    "the 128 knob positions"
                    % (i, e["total"], len(gaps), gaps[:8]))

        # THE BANDED EQUIVALENT: breakpoints must ascend, start at 0 and
        # stay inside the control's range, because a host finds the current
        # member by taking the last one at or below the knob. A set that
        # broke any of those would name the wrong band rather than fail,
        # which is the failure mode worth paying a check for.
        for c in controls:
            e = sets.get(c["set"]) if c["set"] else None
            if not e or not (e["flags"] & EF_BANDED):
                continue
            firsts = [e["first"].get(m) for m in range(e["total"])]
            if any(f is None for f in firsts):
                raise SystemExit("  (%d,%d,%d) %s is banded but some member "
                                 "carries no first value"
                                 % (c["block"], c["inst"], c["ctl"], c["name"]))
            if firsts[0] != 0 or firsts != sorted(firsts) \
               or len(set(firsts)) != len(firsts) or firsts[-1] > c["max"]:
                raise SystemExit(
                    "  (%d,%d,%d) %s has band breakpoints %s against max %d "
                    "-- they must start at 0, ascend, not repeat, and stay in "
                    "range, or a host names the wrong band."
                    % (c["block"], c["inst"], c["ctl"], c["name"],
                       firsts, c["max"]))
        unknown = sorted({c["set"] for c in controls
                          if c["set"] and c["set"] not in sets})
        if unknown:
            raise SystemExit("  controls reference label sets %s that the "
                             "reply never sent" % unknown)

        used = sum(1 for c in controls if c["set"])
        print()
        print("  %d label sets, %d member names, referenced by %d of the %d "
              "controls"
              % (len(sets), sum(len(e["names"]) for e in sets.values()),
                 used, len(controls)))
        print("  every set's size is its control's max + 1, and no set has a "
              "hole in it")
        print()
        print("  %-4s %-8s %-5s %s" % ("set", "members", "", "names"))
        for i, e in sorted(sets.items()):
            names = [e["names"][m] for m in range(e["total"])]
            shown = ", ".join(names[:8]) + (" ..." if len(names) > 8 else "")
            print("  %-4d %-8d %-5s %s"
                  % (i, e["total"],
                     "SNAP" if e["flags"] & EF_DYNAMIC else "", shown))
        if any(e["flags"] & EF_DYNAMIC for e in sets.values()):
            print("  SNAP: those members follow the loaded TYPEs and are a "
                  "snapshot, exactly like the DYNAMIC controls above --")
            print("        re-read the block when a TYPE moves rather than "
                  "trusting a cached copy.")

    # --- THE VALUE SETS ----------------------------------------------------
    #
    # The other half of the same answer: not what step 4 is CALLED but what
    # step 72 is WORTH. Checked the same way and for the same two silent
    # failures -- a set with a hole leaves a position unreadable, and a set
    # whose size is not the control's max + 1 means the host runs off the end
    # of the table on the positions the device will happily accept.
    if vsets:
        for i, e in sorted(vsets.items()):
            miss = [m for m in range(e["total"]) if m not in e["values"]]
            if miss:
                raise SystemExit("  value set %d is missing steps %s -- a "
                                 "record was dropped" % (i, miss[:8]))
        bad = [(c, vsets[c["vset"]]) for c in controls
               if c["vset"] and c["vset"] in vsets
               and vsets[c["vset"]]["total"] != c["max"] + 1]
        if bad:
            c, e = bad[0]
            raise SystemExit(
                "  (%d,%d,%d) %s has max %d -- %d steps -- but its value set "
                "holds %d numbers. A host would run off the end of the table "
                "on a position the device accepts."
                % (c["block"], c["inst"], c["ctl"], c["name"], c["max"],
                   c["max"] + 1, e["total"]))
        unknown = sorted({c["vset"] for c in controls
                          if c["vset"] and c["vset"] not in vsets})
        if unknown:
            raise SystemExit("  controls reference value sets %s that the "
                             "reply never sent" % unknown)
        # A control cannot be both: a step with a name has no number and a
        # step with a number has no name. The device asserts it too
        # (test_blocks.cc, "no kind is both an enumeration and a quantity");
        # this is the wire agreeing.
        both = [c for c in controls if c["set"] and c["vset"]]
        if both:
            c = both[0]
            raise SystemExit("  (%d,%d,%d) %s claims a label set AND a value "
                             "set" % (c["block"], c["inst"], c["ctl"],
                                      c["name"]))

        used = sum(1 for c in controls if c["vset"])
        print()
        print("  %d value sets, %d numbers, referenced by %d of the %d "
              "controls"
              % (len(vsets), sum(len(e["values"]) for e in vsets.values()),
                 used, len(controls)))
        print("  every set's size is its control's max + 1, and no control "
              "is both named and measured")
        print()
        print("  %-4s %-8s %-6s %-5s %-5s %s"
              % ("set", "kind", "unit", "steps", "", "0 .. max, as the device "
                 "computes them"))
        for i, e in sorted(vsets.items()):
            lo = value_fmt(e, 0)
            hi = value_fmt(e, e["total"] - 1)
            mid = value_fmt(e, (e["total"] - 1) // 2)
            tag = ("SNAP " if e["flags"] & VF_DYNAMIC else "") + \
                  ("FINE" if e["flags"] & VF_INTERP else "")
            print("  %-4d %-8s %-6s %-5d %-5s %s .. %s .. %s"
                  % (i, kind_name(e["kind"]), e["unit"] or "-", e["total"],
                     tag, lo, mid, hi))
        print("  FINE: the Q8 fraction interpolates linearly between two "
              "published numbers,")
        print("        which is the same arithmetic the panel runs, in the "
              "same unit.")
        if any(e["flags"] & VF_DYNAMIC for e in vsets.values()):
            print("  SNAP: computed from the patch -- the reverb's decay in "
                  "seconds needs the channel's")
            print("        own ROOM, and the four rooms differ by sixteen. "
                  "Re-read when ROOM or TYPE moves.")

    # Instance 0 of each block is the readable summary of a WHOLE walk. A
    # narrow describe was asked for by instance, so list what it returned --
    # `describe MD 31` showing nothing was the first version of this.
    rows = controls if (full or not whole) else \
        [c for c in controls if c["inst"] == 0]
    print("\n  %-14s %-8s %-12s %-4s %-4s %-8s %s"
          % ("triple", "block", "name", "max", "def", "kind",
             "patch byte / default, by name or in its unit"))
    for c in rows:
        b = blocks[c["block"]]
        tag = ""
        if c["flags"] & CF_INERT:
            tag = "inert on this type"
        elif c["flags"] & CF_DYNAMIC:
            tag = "dynamic"
        # THE DEFAULT, SPELLED. The column that makes the label sets
        # visible at a glance, and the reference a plugin checks itself
        # against: "FX1 TYPE def 0" beside "FX1 TYPE def 0  OFF".
        lbl = member_name(sets, c, c["def"])
        # ... or MEASURED, where the control is a quantity rather than a
        # choice: "F1 CUT def 64" beside "F1 CUT def 64  1046.500Hz". This
        # is the whole point of the value sets and the only place in this
        # tool where it is visible control by control.
        if lbl is None:
            lbl = value_text(vsets, c, c["def"])
        if lbl and tag:   tag = "%s   %s" % (lbl, tag)
        elif lbl:         tag = lbl
        elif tag:         tag = "   " + tag
        print("  (%2d,%3d,%3d) %-8s %-12s %-4d %-4d %-8s %-4d %s"
              % (c["block"], c["inst"], c["ctl"], b["name"], c["name"],
                 c["max"], c["def"], kind_name(c["kind"]), c["off"], tag))
    if not full and whole:
        print("\n  instance 0 of each block shown; --full lists all %d"
              % len(controls))


def offset_map(br, nfo):
    """patch byte -> "(block, inst, ctl) NAME", from the DEVICE.

    This is the join the descriptors exist to make: a 45 CHANGE frame reports
    OFFSETS into the patch image, and a triple that could not be located in
    that image would leave the host re-deriving the mapping from a copy of
    fm1_blocks.h -- the mirrored constant the whole address exists to delete.
    Every number here came off the wire.

    Returns None when the instrument predates DESCRIBE; the caller falls back
    to where(), which parses the headers and is the older, weaker answer.
    """
    if not nfo["feat"] & FEAT_PARAM:
        return None
    blocks, controls, fields, _, _ = br.describe()
    out = {}
    for c in controls:
        b = blocks[c["block"]]
        out[c["off"]] = "(%s,%d,%d) %s" % (b["name"], c["inst"], c["ctl"],
                                           c["name"])
        if b["flags"] & BF_VOICE and "fine" in fields and "p" in fields:
            out[fields["fine"]["off"] + c["off"] - fields["p"]["off"]] = \
                "(%s,%d,%d) %s (fine)" % (b["name"], c["inst"], c["ctl"],
                                          c["name"])
    for k, f in fields.items():
        if k in ("p", "g", "fine"):
            continue                 # covered control by control above
        for i in range(f["len"]):
            out.setdefault(f["off"] + i,
                           k if f["len"] == 1 else "%s[%d]" % (k, i))
    return out


def watch(br, nfo):
    # A MIRROR, not just a feed. The FX slots cannot be named without
    # knowing what each channel currently is, so the host keeps the patch
    # and applies every delta to it -- which is what a plugin has to do
    # anyway, and makes the naming fall out of the state it already holds.
    state = bytearray(br.dump())
    # Named from the device where it can be. The FX labels still go stale on
    # a TYPE change, so the map is rebuilt when one arrives -- the same 25
    # records a plugin re-reads, not the whole walk... which this tool does
    # take, because it is a tool and the simplicity is worth 0.13 s.
    omap = offset_map(br, nfo)
    fx_type_offsets = set()
    if omap:
        fx_type_offsets = {o for o, s in omap.items()
                           if s.startswith("(FX,") and s.endswith("TYPE")}
    br.subscribe(True)
    print("  watching. turn something on the device -- Ctrl-C to stop")
    try:
        while True:
            for off, data in br.changes(timeout=1.0):
                # Applied BEFORE naming: a TYPE change in the same frame as
                # its slots has to rename them, not label them as the effect
                # that was there a moment ago.
                state[off:off + len(data)] = data
                if omap and fx_type_offsets & set(range(off, off + len(data))):
                    omap = offset_map(br, nfo)   # the FX labels just changed
                for k, v in enumerate(data):
                    name = (omap.get(off + k) if omap else None) \
                        or where(off + k, nfo, state)
                    print("    %-34s = %3d" % (name, v))
    except KeyboardInterrupt:
        print("\n  done")
    finally:
        try:
            br.subscribe(False)
        except SystemExit:
            pass


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("action",
                    choices=["info", "dump", "load", "verify", "watch",
                             "bench", "save", "describe", "get", "set"])
    ap.add_argument("file", nargs="?")
    ap.add_argument("args", nargs="*",
                    help="describe [BLOCK [INST]]; get BLOCK INST CTL; "
                         "set BLOCK INST CTL VALUE. BLOCK is a name the "
                         "device reports (FX, LFO, EQ ...) or its number.")
    ap.add_argument("--full", action="store_true",
                    help="describe: list every control, not instance 0 only")
    ap.add_argument("--port", default="MD-One",
                    help="substring of the MIDI port name. The default matches the "
                         "MD-One by product name so another FM-1 on the same bench "
                         "cannot be written to by accident; pass FM-1 to loosen it.")
    ap.add_argument("--clear", action="store_true",
                    help="bench: zero the peaks after reading them")
    ap.add_argument("--watch", action="store_true",
                    help="bench: keep reading, so a peak can be seen settle")
    ap.add_argument("--interval", type=float, default=1.0,
                    help="bench --watch: seconds between reads (default 1.0). "
                         "Reading faster widens the MIDI gap being measured.")
    ap.add_argument("--pipe", choices=["on", "off"],
                    help="bench: throw the FX rack pipeline first. ON moves "
                         "the rack to core 1 and the whole output one block "
                         "later -- 5.804 ms. Not stored; off at every boot.")
    ap.add_argument("--selftest", action="store_true",
                    help="bench: parse a synthetic frame, no device needed")
    a = ap.parse_args()

    if a.action == "bench" and a.selftest:
        selftest()
        return

    try:
        br = Bridge(a.port)
    except ImportError:
        raise SystemExit("needs mido and python-rtmidi (pip install mido python-rtmidi)")

    try:
        nfo = br.info()
        print("MD-One on %s" % br.port)
        print("  bridge protocol %d, patch magic 0x%02X" % (nfo["proto"], nfo["magic"]))
        print("  %d voices, %d params each, %d globals, %d bytes a patch"
              % (nfo["voices"], nfo["params"], nfo["globals"], nfo["bytes"]))
        # WHICH INSTRUMENT, not which build. Everything above is the same on
        # every FM-1 running this firmware; this is the only line that tells
        # two of them apart, and it is checkable -- the serial is the string
        # Windows shows for the device.
        if nfo["uid"]:
            print("  unit %s  (flash UID %s)"
                  % (nfo["serial"], nfo["uid"].hex().upper()))
        else:
            print("  unit: this firmware reports no UID -- units can only be "
                  "told apart by port name")
        if nfo["feat"] & FEAT_PARAM:
            print("  %d parameter blocks, addressed as (block, instance, control)"
                  % nfo["blocks"])
        if nfo["feat"] & FEAT_ENUM:
            # THE NUMBER A CACHED PROFILE IS KEYED ON. It is a digest of the
            # descriptor walk itself -- every name, max, default, kind,
            # offset and label set -- so there is no constant anybody has to
            # remember to bump and no way for it to agree with a profile it
            # no longer describes. Store it beside the cache; walk again when
            # it moves.
            print("  %s, descriptor revision %04X"
                  % ("enumeration labels and real units"
                     if nfo["feat"] & FEAT_UNIT else "enumeration labels",
                     nfo["rev"]))
        if a.action == "info":
            return

        # `file` eats the first positional whatever it is called, so the
        # triple arrives split across the two.
        rest = ([a.file] if a.file else []) + list(a.args)

        if a.action in ("describe", "get", "set"):
            if not nfo["feat"] & FEAT_PARAM:
                raise SystemExit("this firmware has no parameter address "
                                 "(INFO reports no features). Flash a build "
                                 "with bridge.c's DESCRIBE in it.")

        if a.action == "describe":
            blk = inst = None
            if rest:
                blk = pick_block(br.block_table(nfo["blocks"]), rest[0])
                if len(rest) > 1:
                    inst = int(rest[1], 0)
            describe(br, nfo, blk, inst, a.full)
            return

        if a.action in ("get", "set"):
            want = 3 if a.action == "get" else 4
            if len(rest) != want:
                raise SystemExit("%s takes BLOCK INST CTL%s"
                                 % (a.action, "" if want == 3 else " VALUE"))
            blocks = br.block_table(nfo["blocks"])
            blk = pick_block(blocks, rest[0])
            inst, ctl = int(rest[1], 0), int(rest[2], 0)
            if a.action == "get":
                v = br.param_get(blk, inst, ctl)
            else:
                v = br.param_set(blk, inst, ctl, int(rest[3], 0))
            # Named from the device's own descriptor for that one control,
            # which for an FX slot means the label its loaded TYPE gives it.
            _, one, _, sets, vsets = br.describe(blk, inst)
            c = next((c for c in one if c["ctl"] == ctl), None)
            nm = c["name"] if c else "?"
            # AND THE VALUE BY NAME WHERE IT HAS ONE. "FX1 TYPE = 9" is a
            # number the player has to look up; the device already knows the
            # word, so print the word and keep the number beside it.
            # ... and BY VALUE where it has one of those instead. "F1 CUT =
            # 72" is the knob repeating its own position back; the device
            # already knows it is 1046.500 Hz.
            lbl = member_name(sets, c, v) if c else None
            if lbl is None and c:
                lbl = value_text(vsets, c, v)
            print("  (%s, %d, %d) %-12s = %d%s"
                  % (blocks[blk]["name"], inst, ctl, nm, v,
                     "  %s" % lbl if lbl else ""))
            return

        if a.action == "watch":
            watch(br, nfo)
            return

        if a.action == "save":
            # The sound WILL break: the sector erase runs with the
            # interrupts off and the audio ISR cannot run inside it. That
            # is the whole reason this command exists.
            br.save()
            t = br.telemetry()
            print("  saved. sector erase %d us, page programs %d us"
                  % (t.get("erase_us", 0), t.get("prog_us", 0)))
            return

        if a.action == "bench":
            if a.pipe:
                # BEFORE the clear, never after. Throwing the switch moves
                # the load by more than any knob on the instrument, and the
                # peak is a max-hold: setting the measurement up has to
                # happen on the far side of the zeroing or the transient of
                # setting it up is the number it reports.
                br.pipe(a.pipe == "on")
                print("  FX pipeline %s" % a.pipe)
            bench(br, a.clear, a.watch, a.interval)
            return

        if a.action == "dump":
            if not a.file:
                raise SystemExit("dump needs a file to write")
            p = br.dump()
            if len(p) != nfo["bytes"]:
                raise SystemExit("got %d bytes, the device says %d" % (len(p), nfo["bytes"]))
            open(a.file, "wb").write(p)
            print("  read %d bytes -> %s" % (len(p), a.file))

        elif a.action == "load":
            if not a.file:
                raise SystemExit("load needs a file to read")
            p = open(a.file, "rb").read()
            # Checked HERE rather than after sending: a patch of the right
            # length from another firmware is the failure that loads cleanly
            # and sounds wrong, and the magic is what separates the two.
            if len(p) != nfo["bytes"]:
                raise SystemExit("%s is %d bytes, this firmware wants %d"
                                 % (a.file, len(p), nfo["bytes"]))
            if p[0] != nfo["magic"]:
                raise SystemExit("%s was written by patch format 0x%02X, "
                                 "this firmware is 0x%02X" % (a.file, p[0], nfo["magic"]))
            br.load(p)
            print("  wrote %d bytes, applied" % len(p))

        elif a.action == "verify":
            # IT TAKES NO FILE, AND SAYING SO IS WORTH FOUR LINES. The
            # positional is shared with load and dump, so `verify foo.mdpatch`
            # parsed, ran, ignored the name and printed "identical after a
            # restore" -- which reads as a statement about foo.mdpatch and is
            # a statement about the device's own bytes. Read that way during
            # a diagnosis it answers a question nobody asked, convincingly.
            if a.file:
                raise SystemExit("verify takes no file: it dumps the device, "
                                 "loads that dump back and compares. To check "
                                 "a file against the device, dump to a second "
                                 "file and diff the two.")
            # The round trip that matters: what comes back after a restore
            # has to be what went in, or patch management is built on sand.
            before = br.dump()
            br.load(before)
            after = br.dump()
            if before != after:
                bad = [i for i in range(len(before)) if before[i] != after[i]]
                raise SystemExit("  round trip differs at %d of %d bytes, first at %d"
                                 % (len(bad), len(before), bad[0]))
            print("  round trip: %d bytes, identical after a restore" % len(before))
    finally:
        br.close()


if __name__ == "__main__":
    main()
