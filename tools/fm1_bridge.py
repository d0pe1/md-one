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

C_HELLO, C_DUMP, C_LOAD_BEGIN, C_LOAD_DATA, C_LOAD_END = 1, 2, 3, 4, 5
R_INFO, R_DATA, R_END, R_ACK = 0x41, 0x42, 0x43, 0x44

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


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("action", choices=["info", "dump", "load", "verify"])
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
