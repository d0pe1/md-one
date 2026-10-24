#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""FM-Bridge: read and restore MD-One patches over MIDI SysEx.

The device side is firmware/firmware/src/bridge.c; the frame format and the
command numbers are documented there and mirrored below.

    fm1_bridge.py info
    fm1_bridge.py dump  my.mdpatch
    fm1_bridge.py load  my.mdpatch
    fm1_bridge.py verify            # dump, restore, dump again, compare

NOTHING HERE HARDCODES A PATCH LAYOUT. The sizes come from the device's own
INFO reply and are checked before a byte is sent, because the one way this
can fail quietly is by writing a patch built for another firmware into the
right number of bytes at the wrong offsets -- which loads cleanly and simply
sounds wrong. Needs mido with python-rtmidi.
"""

import argparse
import queue
import time

ID = (0x7D, 0x4D, 0x31)          # non-commercial manufacturer ID, then "M1"

C_HELLO, C_DUMP, C_LOAD_BEGIN, C_LOAD_DATA, C_LOAD_END, C_SUBSCRIBE = 1, 2, 3, 4, 5, 6
R_INFO, R_DATA, R_END, R_ACK, R_CHANGE = 0x41, 0x42, 0x43, 0x44, 0x45

ACK = {
    0: "ok",
    1: "chunks arrived out of order",
    2: "more bytes than the patch holds",
    3: "the image did not check",
    4: "the host and the firmware disagree about the patch",
    5: "data without a begin",
}

CHUNK = 112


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


class Bridge:
    def __init__(self, match="FM-1"):
        import mido
        self.mido = mido
        self.q = queue.Queue()
        ins = [n for n in dict.fromkeys(mido.get_input_names()) if match in n]
        outs = [n for n in dict.fromkeys(mido.get_output_names()) if match in n]
        if not ins or not outs:
            raise SystemExit(
                "no MD-One found. ports in: %s / out: %s"
                % (list(mido.get_input_names()), list(mido.get_output_names())))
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

    def expect_ack(self, what):
        cmd, body = self.recv()
        if cmd != R_ACK or not body:
            raise SystemExit("%s: expected an ack, got command 0x%02X" % (what, cmd))
        if body[0] != 0:
            raise SystemExit("%s: %s" % (what, ACK.get(body[0], "error %d" % body[0])))

    def info(self):
        self.send(C_HELLO)
        cmd, b = self.recv()
        if cmd != R_INFO or len(b) < 8:
            raise SystemExit("not an INFO reply (command 0x%02X)" % cmd)
        return {
            "proto": b[0], "magic": b[1], "voices": b[2],
            "params": b[3], "globals": b[4] | (b[5] << 8),
            "bytes": b[6] | (b[7] << 8),
        }

    def dump(self):
        self.send(C_DUMP)
        buf, want = bytearray(), None
        while True:
            cmd, b = self.recv()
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

    def subscribe(self, on=True):
        self.send(C_SUBSCRIBE, bytes([1 if on else 0]))
        self.expect_ack("subscribe")

    def changes(self, timeout):
        """Deltas the device pushed, as (offset, bytes). [] on a quiet tick.

        Only CHANGE frames; an ack or a dump arriving here would mean the
        two ends are out of step, and silently eating it would hide that.
        """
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


def watch(br, nfo):
    # A MIRROR, not just a feed. The FX slots cannot be named without
    # knowing what each channel currently is, so the host keeps the patch
    # and applies every delta to it -- which is what a plugin has to do
    # anyway, and makes the naming fall out of the state it already holds.
    state = bytearray(br.dump())
    br.subscribe(True)
    print("  watching. turn something on the device -- Ctrl-C to stop")
    try:
        while True:
            for off, data in br.changes(timeout=1.0):
                # Applied BEFORE naming: a TYPE change in the same frame as
                # its slots has to rename them, not label them as the effect
                # that was there a moment ago.
                state[off:off + len(data)] = data
                for k, v in enumerate(data):
                    print("    %-30s = %3d" % (where(off + k, nfo, state), v))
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
                    choices=["info", "dump", "load", "verify", "watch"])
    ap.add_argument("file", nargs="?")
    ap.add_argument("--port", default="FM-1", help="substring of the MIDI port name")
    a = ap.parse_args()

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
        if a.action == "info":
            return

        if a.action == "watch":
            watch(br, nfo)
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
