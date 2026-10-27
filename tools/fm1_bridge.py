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
C_TELEMETRY = 7
R_INFO, R_DATA, R_END, R_ACK, R_CHANGE, R_TELE = 0x41, 0x42, 0x43, 0x44, 0x45, 0x46

T_CLEAR = 0x01                   # zero the peaks AFTER sampling them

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

    def telemetry(self, clear=False):
        """One TELE frame, parsed. `clear` zeroes the peaks after sampling."""
        self.send(C_TELEMETRY, bytes([T_CLEAR if clear else 0]))
        cmd, b = self.recv()
        if cmd != R_TELE:
            raise SystemExit("expected telemetry, got command 0x%02X" % cmd)
        return parse_tele(b)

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


# --- telemetry -------------------------------------------------------------
#
# The device side is br_telemetry in firmware/firmware/src/bridge.c, and the
# argument for this shape is written out there. The short of it: the frame
# carries RAW 24 MHz TICKS and the numbers needed to divide them, never a
# percentage of a clock nobody has measured. The 240 MHz core figure the rest
# of the repository quotes is marked "[community]" and this firmware sets no
# PLL, so a budget derived from it would be a guess wearing a decimal point.
#
# What IS trustworthy is TIMER4, free-running off the 24 MHz crystal, and the
# 44100 Hz the DAC is clocked at. Both arrive in the frame rather than being
# written down here, so this tool cannot drift away from the firmware the way
# a mirrored constant does.

TELE_LEN = 52                    # BR_TELE_REV 1; a longer frame is a newer one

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
)

CPU1 = {0: "never started", 1: "up", 2: "bad job", 3: "timed out"}


def parse_tele(b):
    if len(b) < TELE_LEN:
        raise SystemExit("telemetry frame is %d bytes, this host wants %d -- "
                         "older firmware?" % (len(b), TELE_LEN))
    t = {"rev": b[0]}
    for name, off, width in TELE_FIELDS:
        t[name] = int.from_bytes(b[off:off + width], "little")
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
    out.append("  bench patch %s   %d voices (%d here / %d offered)   "
               "core1 %s (%08X)%s"
               % (name, t["voices"], t["split"], t["voices"] - t["split"],
                  CPU1.get(t["cpu1"], "state %d" % t["cpu1"]), t["c1_trace"],
                  "   EDITED" if t["dirty"] else ""))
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
    out.append("  measured CPU: mixed loop %s MIPS, ALU loop %s MIPS "
               "(no clock assumed)"
               % (fmt_x10(t["mips_x10"]), fmt_x10(t["alu_mips_x10"])))
    return "\n".join(out)


def bench_row(t):
    """One line, for watching a peak settle."""
    n = t["load_frames"] or 1
    pn = t["load_peak_frames"] or n
    return ("  %7d blk   now %6s%%   peak %6s%%   gap %8s ms   "
            "paint %8s ms"
            % (t["load_blocks"],
               fmt_x10(pct_x10(t["load_ticks"], n, t)),
               fmt_x10(pct_x10(t["load_peak"], pn, t)),
               fmt_ms(t["midi_gap_peak"], t), fmt_ms(t["paint_peak"], t)))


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

    body = (bytes([1])
            + w(109088, 4) + w(118000, 4)       # last / peak block ticks
            + w(256, 2) + w(256, 2)             # frames, frames at the peak
            + w(1723, 4)                        # blocks since the clear
            + w(24000, 4) + w(62400, 4)         # MIDI gap, paint
            + w(3120, 4)                        # what the last call cost
            + bytes([24]) + w(44100, 4)         # the crystal, the sample rate
            + w(944, 2) + w(2103, 2)            # MIPS in tenths
            + bytes([0, 5, 3, 4, 1])            # bench lvl/n, split, voices, cpu1
            + w(0xC1000002, 4) + w(123456, 4)   # breadcrumb, uptime ms
            + bytes([0]))
    assert len(body) == TELE_LEN, len(body)

    wire = pack7(body)                          # exactly what br_send sends
    t = parse_tele(unpack7(wire))
    assert t["load_ticks"] == 109088 and t["fs"] == 44100
    assert t["c1_trace"] == 0xC1000002
    print("  SELFTEST -- a SYNTHETIC frame, not a device. Invented numbers.")
    print("  %d body bytes -> %d on the wire -> parsed back identical\n"
          % (len(body), len(wire)))
    print(bench_table(t, load_bench_names()))
    print("\n  one watch row from the same frame:")
    print(bench_row(t))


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
                    choices=["info", "dump", "load", "verify", "watch", "bench"])
    ap.add_argument("file", nargs="?")
    ap.add_argument("--port", default="FM-1", help="substring of the MIDI port name")
    ap.add_argument("--clear", action="store_true",
                    help="bench: zero the peaks after reading them")
    ap.add_argument("--watch", action="store_true",
                    help="bench: keep reading, so a peak can be seen settle")
    ap.add_argument("--interval", type=float, default=1.0,
                    help="bench --watch: seconds between reads (default 1.0). "
                         "Reading faster widens the MIDI gap being measured.")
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
        if a.action == "info":
            return

        if a.action == "watch":
            watch(br, nfo)
            return

        if a.action == "bench":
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
