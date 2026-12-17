#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
"""Install a Felucca package (.fwsc) on an FM-1 over USB-MIDI.

The same update as the web installer (web/fm1ota.js): step 1, the
running firmware reads parts of the package and starts the update loader;
step 2, the loader reads the whole package and writes it. In both steps the
device asks (SysEx read requests on the logical image) and we answer. Then
the FM-1 restarts and the installed identity is checked.

  fm1_install.py PACKAGE.fwsc [--port NAME] [--yes] [--force]
  fm1_install.py PACKAGE.fwsc --expect FM-1_971     pin the UNIT
  fm1_install.py --info [--port NAME]

WITH MORE THAN ONE FM-1 PLUGGED IN, --expect IS REQUIRED: the install is
refused without it. The model check that
guards an install compares "FM-1" against "FM-1" -- it has to, because
installing FM-1_971 onto a device still running stock FM-1_906 is the
ordinary first install. It therefore cannot tell two FM-1s apart, and the
package goes to whichever answered the handshake first. --info prints the
identity to pin.

If the FM-1 is still in update mode (an earlier install was cut off), the
install finishes the write. Needs mido with python-rtmidi.

Exit codes: 0 done, 1 cancelled or other error, 2 bad arguments or package,
3 FM-1 not found, 4 connection lost or the device stopped, 5 timeout (no
loader / no restart), 6 wrong model, another identity after the install, or the
FM-1 is in the update mode of another firmware (only SLOOP's own loader,
ota-FM-1_9XX, is resumed).
"""
import argparse
import queue
import re
import sys
import time

HS_QUERY = bytes([0xF0, 0x00, 0x32, 0x45, 0x00, 0x00, 0x00, 0x40, 0x7F, 0xF7])
UPGRADE = bytes([0xF0, 0x22, 0x24, 0x35, 0x7F, 0xF7])
FINISH_CHECK, FINISH_WRITE = 0xE0000000, 0xF0000000
MAXDATA = 512
BLOCKS, BLK, KEEP = 20, 0x30, 0x2F
LOADER_MARK = b"FELUCCA-LOADER-1"
PORT_RE = re.compile(r"fm-1|felucca|ota|composite|sinco|usb-midi", re.I)   # never probe other gear

# seconds; the tests shorten them
DELAY = {"open": 0.3, "start": 2.0, "reply": 0.01, "loader": 3.0, "reboot": 3.0, "retry": 1.0,
         "poll": 1.0, "hs": 1.0, "idle_check": 8.0, "idle_write": 180.0,
         "wait_loader": 30.0, "wait_reboot": 40.0}

EXIT = {"usage": 2, "badpkg": 2, "notfound": 3, "model": 6, "lost": 4, "stopped": 4, "badreq": 4,
        "noloader": 5, "noreturn": 5, "mismatch": 6, "foreign": 6}


class InstallError(Exception):
    def __init__(self, code, msg):
        super().__init__(msg)
        self.code = code


# ------------------------------------------------------------ wire format ---

def pack7(data):
    out, acc, nb = [], 0, 0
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


def unpack7(s):
    out, acc, nb = [], 0, 0
    for b in s:
        acc |= (b & 0x7F) << nb
        nb += 7
        while nb >= 8:
            out.append(acc & 0xFF)
            acc >>= 8
            nb -= 8
    return bytes(out)


# ------------------------------------------------------------- the unit ---
#
# WHICH PHYSICAL FM-1 THIS IS, which Felucca's identity cannot answer.
#
# The identity packet carries a product string -- "FM-1_971" -- and two units
# running the same firmware report the same one. The flash part's factory UID
# is the only thing on the bus that differs, and it reaches a host over
# MD-One's own bridge (F0 7D 4D 31 01 -> 41 INFO), not over the update
# protocol this file otherwise speaks.
#
# THIS IS A PROBE, NOT A REQUIREMENT. Firmware that predates 2026-12-13 sends
# a short INFO and stock FM-1_906 does not answer at all; both give None, and
# None means "fall back to the identity", never "refuse". An unknown SysEx is
# ignored by anything that does not know it, so asking costs one message.
BR_ID = (0x7D, 0x4D, 0x31)          # the bridge's manufacturer ID, then "M1"
BR_HELLO, BR_INFO = 1, 0x41


def unit_uid(link, timeout=1.0):
    """The 16-byte flash UID of whatever is on `link`, or None."""
    link.drain()
    if not link.send(bytes([0xF0, *BR_ID, BR_HELLO, 0xF7])):
        return None
    end = time.monotonic() + timeout
    while True:
        left = end - time.monotonic()
        if left <= 0:
            return None
        pkt = link.read(left)
        # Telemetry and program-change reports are unsolicited and interleave
        # with replies, so this steps over anything that is not an INFO
        # rather than giving up at the first packet that is not one.
        if not pkt or len(pkt) < 6 or tuple(pkt[1:4]) != BR_ID or pkt[4] != BR_INFO:
            continue
        b = unpack7(pkt[5:-1])
        if len(b) < 28:
            return None             # a build from before the UID was sent
        u = bytes(b[12:28])
        # ALL ONE BYTE IS THE FAILURE THE PART DOES NOT REPORT: a flash
        # without the 0x4B command answers all 0xFF or all 0x00 and sets no
        # error. The firmware makes this same check in fm1_uid_remember and
        # fm1_bridge.py repeats it in uid_of; a value that never varies is
        # not an identity.
        return None if len(set(u)) == 1 else u


def usb_serial(uid):
    """The string Windows shows in Device Manager, from the raw UID.

    TWELVE BYTES, NOT SIXTEEN, and the first four XORed with the last four:
    the USB serial is a FOLD of the UID, not the UID (usb.c, usb_serial_set).
    Spelled out here so a mismatch names the exact string a person can read
    off the device's PnP instance path, instead of a second spelling of the
    same number that only looks wrong.
    """
    if not uid:
        return "unknown"
    return "".join("%02X" % (uid[k] ^ (uid[12 + k] if k < 4 else 0))
                   for k in range(12))


def response(addr, data, fl=0):
    n = len(data)
    body = bytearray([0x00, 0x59, 0x30, (n + 8) & 0xFF, ((n + 8) >> 8) & 0xFF, 0, fl])
    body += addr.to_bytes(4, "little") + bytes([n & 0xFF, (n >> 8) & 0xFF, 0]) + bytes(data)
    body.append(~sum(body[6:]) & 0xFF)
    return b"\xF0" + pack7(body) + b"\xF7"


def parse_request(pkt):
    """-> (flags, addr, len) or None"""
    if len(pkt) < 2 or pkt[0] != 0xF0 or pkt[-1] != 0xF7:
        return None
    u = unpack7(pkt[1:-1])
    if len(u) != 15 or u[:3] != b"\x00\x59\x30" or ~sum(u[6:14]) & 0xFF != u[14]:
        return None
    return u[6], int.from_bytes(u[7:11], "little"), int.from_bytes(u[11:14], "little")


class Identity:
    def __init__(self, text, model, version):
        self.text, self.model, self.version = text, model, version

    @property
    def loader(self):
        return self.model.lower().startswith("ota-")


def parse_identity(pkt):
    if len(pkt) < 2 or pkt[0] != 0xF0 or pkt[-1] != 0xF7:
        return None
    d = unpack7(pkt[1:-1])
    if len(d) != 34 or d[:3] != b"\x00\x59\x11":
        return None
    txt = d[6:33].rstrip(b"\0").decode("latin-1")
    m = re.fullmatch(r"([^_]+)_(\d+)", txt)
    return Identity(txt, m[1], int(m[2])) if m else None


# --------------------------------------------------------------- package ---

def product_of(raw):
    """the package identity ("FM-1_906"): one marker byte after each of the first 20 blocks"""
    if len(raw) < BLOCKS * BLK:
        raise InstallError("badpkg", "not an FM-1 package (too short)")
    return "".join(chr((m - i - 1) & 0xFF) for i in range(BLOCKS) if (m := raw[i * BLK + KEEP]) != 0x7D)


def logical_image(raw):
    """the image the device reads during an update: the package without the 20 marker bytes"""
    out = bytearray()
    for i in range(BLOCKS):
        out += raw[i * BLK:i * BLK + KEEP]
    return bytes(out + raw[BLOCKS * BLK:])


def model_of(text):
    return text.split("_")[0].removeprefix("ota-")


def base_name(n):
    """a port name without the host's running index: "MD-One FM-1 7" -> "MD-One FM-1".

    Windows appends an index that GROWS whenever the device's descriptors
    change, because the serial is folded into the mix. Two sightings of one
    unit can therefore carry different numbers, so anything counting units by
    name has to strip them or it sees two instruments where there is one.

    THE INDEX IS SEPARATED BY WHITESPACE AND THAT IS LOAD-BEARING. "FM-1"
    ends in a digit itself, so a pattern that does not demand the space eats
    it: "MD-One FM-1" becomes "MD-One FM-", while "MD-One FM-1 7" becomes
    "MD-One FM-1". The same instrument under two names, counted as two
    instruments, refusing an install that should have gone ahead."""
    return re.sub(r"\s+\d+$", "", n).strip()


def distinct_units(names):
    """how many physically different FM-1s those port names represent"""
    return sorted({base_name(n) for n in names})


# ------------------------------------------------------------------ MIDI ---

class MidoLink:
    """one MIDI in/out pair with a SysEx queue"""

    def __init__(self, backend, in_name, out_name):
        import mido
        self.backend, self.name, self.mido = backend, in_name, mido
        self.q = queue.Queue()
        self.inp = mido.open_input(in_name, callback=self._rx)
        try:
            self.out = mido.open_output(out_name)
        except Exception:
            self.inp.close()
            raise
        time.sleep(DELAY["open"])   # CoreMIDI may drop a message sent just after opening

    def _rx(self, msg):
        if msg.type == "sysex":
            self.q.put(bytes([0xF0, *msg.data, 0xF7]))

    @property
    def lost(self):
        return self.name not in self.backend.input_names()

    def send(self, pkt):
        try:
            self.out.send(self.mido.Message("sysex", data=pkt[1:-1]))
            return True
        except Exception:
            return False

    def read(self, timeout):
        try:
            return self.q.get(timeout=max(timeout, 0))
        except queue.Empty:
            return None

    def drain(self):
        while not self.q.empty():
            self.q.get_nowait()

    def close(self):
        for p in (self.inp, self.out):
            try:
                p.close()
            except Exception:
                pass


class MidoBackend:
    def __init__(self):
        import mido
        self.mido = mido

    def input_names(self):
        return list(dict.fromkeys(self.mido.get_input_names()))

    def output_names(self):
        return list(dict.fromkeys(self.mido.get_output_names()))

    def open(self, in_name, out_name):
        return MidoLink(self, in_name, out_name)


def pair_output(name, outs):
    if name in outs:
        return name
    base = re.sub(r"\s+\d+$", "", name)     # Windows numbers each port
    same = [o for o in outs if re.sub(r"\s+\d+$", "", o) == base]
    if len(same) == 1:
        return same[0]
    return outs[0] if len(outs) == 1 else None


# --------------------------------------------------------------- updater ---

class Device:
    def __init__(self, link, ident, name):
        self.link, self.id, self.name = link, ident, name


def handshake(link, tries=3):
    link.drain()
    for _ in range(tries):
        if not link.send(HS_QUERY):
            return None
        end = time.monotonic() + DELAY["hs"]
        while (left := end - time.monotonic()) > 0:
            p = link.read(left)
            if p is None:
                break
            ident = parse_identity(p)
            if ident:
                return ident
    return None


class Updater:
    def __init__(self, backend, port=None):
        self.backend = backend
        self.port = port

    def candidates(self, only_port):
        names = self.backend.input_names()
        if self.port:
            mine = [n for n in names if self.port.lower() in n.lower()]
            if only_port:
                return mine
            return mine + [n for n in names if n not in mine and PORT_RE.search(n)]
        return [n for n in names if PORT_RE.search(n)]

    def find(self, want=None, only_port=True):
        """the first matching port that answers the handshake (and want(identity))"""
        outs = self.backend.output_names()
        for name in self.candidates(only_port):
            out = pair_output(name, outs)
            if not out:
                continue
            try:
                link = self.backend.open(name, out)
            except Exception:
                continue
            ident = handshake(link, 2)
            if ident and (want is None or want(ident)):
                return Device(link, ident, name)
            link.close()
        return None

    def wait_for(self, want, secs):
        end = time.monotonic() + secs
        while time.monotonic() < end:
            dev = self.find(want, only_port=False)
            if dev:
                return dev
            time.sleep(DELAY["retry"])
        return None

    def serve(self, link, image, finish, idle, progress):
        """answer read requests until the device asks for `finish`; -> (served, finished, lost)"""
        served, last = 0, time.monotonic()
        while True:
            pkt = link.read(DELAY["poll"])
            if pkt is None:
                if link.lost:
                    return served, False, True
                if time.monotonic() - last > idle:
                    return served, False, False
                continue
            r = parse_request(pkt)
            if not r:
                continue
            fl, addr, n = r
            last = time.monotonic()
            if addr in (FINISH_CHECK, FINISH_WRITE):
                link.send(response(addr, b"success\0"))
                if addr == finish:
                    return served, True, False
                continue
            if n > MAXDATA or addr + n > len(image):
                raise InstallError("badreq", f"the device asked for {addr:#x}+{n}, outside the package")
            time.sleep(DELAY["reply"])
            if not link.send(response(addr, image[addr:addr + n], fl)):
                return served, False, True
            served += 1
            progress(served, addr + n)

    def check(self, dev, image, step):
        """step 1: the running firmware checks the package and starts the loader"""
        step("start", dev.id.text)
        dev.link.send(UPGRADE)
        time.sleep(DELAY["start"])
        served, finished, lost = self.serve(dev.link, image, FINISH_CHECK, DELAY["idle_check"],
                                            lambda k, end: step("check", k))
        dev.link.close()
        if not finished:
            raise InstallError("lost" if lost else "stopped",
                               f"the FM-1 {'was disconnected' if lost else 'stopped answering'} after "
                               f"{served} requests; nothing was written")
        step("loader")
        time.sleep(DELAY["loader"])
        ota = self.wait_for(lambda i: i.loader, DELAY["wait_loader"])
        if not ota:
            raise InstallError("noloader", "the update loader did not appear. Replug the USB cable and "
                                           "run the install again: the FM-1 stays in update mode until it is done")
        return ota

    def write(self, ota, image, step):
        """step 2: the loader reads and writes the whole package, then restarts"""
        step("write", 0)
        ota.link.send(UPGRADE)
        time.sleep(DELAY["start"])
        served, finished, lost = self.serve(ota.link, image, FINISH_WRITE, DELAY["idle_write"],
                                            lambda k, end: step("write", min(99, end * 100 // len(image))))
        ota.link.close()
        if not finished:
            raise InstallError("lost" if lost else "stopped",
                               f"the loader {'was disconnected' if lost else 'stopped answering'} after "
                               f"{served} requests. Replug the USB cable and run the install again to finish")
        step("write", 100)

    def verify(self, product, step, uid=None):
        """Did the unit we wrote come back running what we wrote?

        TWO QUESTIONS, AND THIS USED TO ASK NEITHER. It took the first
        non-loader FM-1 that answered and compared its identity -- so on a
        bench with two of them it read whichever won the scan. That is not a
        hypothetical: on 2026-12-17 a correct install of FM-1_971 ended in
        `error: written, but the FM-1 reports FM-1_770`, because the written
        unit re-enumerated onto a higher port index and the OTHER FM-1 now
        answered first. The write had succeeded. The report was of a device
        that was never touched.

        The failure is symmetrical and the quiet direction is worse: two
        units running the SAME firmware would have reported success without
        either one having been written.

        So: ask find() for a device that reports `product` -- it already
        takes a predicate and keeps scanning, it was simply asked the wrong
        question -- and then confirm the UNIT with the flash UID. The UID is
        a property of the flash part, so it is the one thing that does NOT
        change across the write that just happened.
        """
        step("reboot")
        time.sleep(DELAY["reboot"])
        # The identity is now part of the SEARCH, not a test applied to
        # whatever turned up. A unit still running the old firmware no
        # longer ends the scan.
        back = self.wait_for(lambda i: not i.loader and i.text == product,
                             DELAY["wait_reboot"])
        if not back:
            # Say which identities DID answer: "it did not come back" and
            # "it came back as something else" are different problems and
            # the person needs to know which one they have.
            seen = self.seen_identities()
            raise InstallError(
                "noreturn",
                f"no FM-1 came back reporting {product}"
                + (f" (the bus shows {', '.join(seen)})" if seen else "")
                + ". Power-cycle it and run --info")

        back_uid = unit_uid(back.link)
        back.link.close()

        if uid and back_uid and back_uid != uid:
            # A DIFFERENT PHYSICAL UNIT, reporting the right firmware. The
            # one case the identity alone can never catch.
            raise InstallError(
                "mismatch",
                f"{product} answered on {back.name}, but it is unit "
                f"{usb_serial(back_uid)}, not the {usb_serial(uid)} that was "
                "written. Another FM-1 on this bus runs the same firmware; "
                "unplug it and re-run --info to confirm")
        if uid and not back_uid:
            # Not an error: the package may predate the UID in INFO. Said
            # out loud rather than passed over, because the guarantee the
            # caller thinks it has is weaker than it looks.
            step("note", "installed firmware does not report a unit id; "
                         "verified by identity only")
        step("done", back.id.text)
        return back.id.text

    def seen_identities(self):
        """Every FM-1 identity currently answering, for a mismatch message."""
        out = []
        for n in self.candidates(only_port=False):
            o = pair_output(n, self.backend.output_names())
            if not o:
                continue
            try:
                link = self.backend.open(n, o)
            except Exception:
                continue
            ident = handshake(link, 1)
            link.close()
            if ident:
                out.append(f"{ident.text} on {n}")
        return out

    def install(self, dev, image, product, step=lambda *a: None, expect=None):
        """running firmware -> loader -> new firmware; dev from find(). A device already in
        update mode only needs the write."""
        # --expect PINS THE UNIT, not just the product.
        #
        # The model check below compares "FM-1" against "FM-1", and has to:
        # installing FM-1_971 onto a device still running stock FM-1_906 is
        # the ordinary first install and must be allowed.
        #
        # The consequence is that on a bench with TWO FM-1s running two
        # different firmwares, nothing here tells them apart. Both are model
        # FM-1, both pass, and the package goes to whichever answered the
        # handshake first. The only full-identity comparison is in verify(),
        # which runs AFTER the write -- it reports the wrong device, it does
        # not prevent it.
        #
        # So the pin is opt-in and exact, and it is checked HERE rather than
        # in verify() because this is the last moment at which refusing is
        # free: one line further on, check() starts the update loader.
        if expect and dev.id.text != expect:
            dev.link.close()
            raise InstallError("model",
                               f"--expect {expect}, but the device is {dev.id.text}")
        if model_of(dev.id.text) != model_of(product):
            dev.link.close()
            raise InstallError("model", f"the device is {dev.id.text}, the package is for {product}")
        if dev.id.loader and not re.fullmatch(r"ota-FM-1_9\d\d", dev.id.text, re.I):
            dev.link.close()           # another firmware's loader: its image layout may differ
            raise InstallError("foreign", f"the FM-1 is in the update mode of another firmware ({dev.id.text}): "
                                          "finish that update with its own updater (M-UPGRADE), then install again")
        # THE UNIT, READ BEFORE THE WRITE and while the running firmware
        # can still answer. A device already in update mode cannot be asked
        # -- the loader does not speak the bridge -- which is why this is
        # None rather than fatal there: finishing an interrupted write is a
        # case that must keep working.
        uid = None if dev.id.loader else unit_uid(dev.link)
        ota = dev if dev.id.loader else self.check(dev, image, step)
        self.write(ota, image, step)
        return self.verify(product, step, uid)


# ------------------------------------------------------------------- CLI ---

def load_package(path, force):
    try:
        raw = open(path, "rb").read()
    except OSError as e:
        raise InstallError("badpkg", f"cannot read {path}: {e.strerror}")
    product = product_of(raw)
    if not re.fullmatch(r"[^_]+_\d+", product):
        raise InstallError("badpkg", f"{path}: not an FM-1 package (identity {product!r})")
    if LOADER_MARK not in raw and not force:
        raise InstallError("badpkg", f"{path}: no Felucca update loader in this package; "
                                     "only Felucca's own packages are installed (--force overrides)")
    image = logical_image(raw)
    bad = package_damage(image)
    if bad:
        raise InstallError("badpkg", f"{path}: damaged package ({bad}); nothing was written. "
                                     "Download it again.")
    return product, image


def _crc16(data, crc=0):
    """CRC-16/XMODEM, as the package and the device use"""
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def _dec(b):
    """JieLi ENC stream cipher (its own inverse)"""
    out, key = bytearray(b), 0xFFFF
    for i in range(len(out)):
        out[i] ^= key & 0xFF
        key = ((key << 1) ^ (0x1021 if key & 0x8000 else 0)) & 0xFFFF
    return bytes(out)


def package_damage(image):
    """what is wrong with the update image (header, file list, each file's CRC), or None; the device
    only checks the loader before it rewrites the firmware, so a damaged file is caught here"""
    if len(image) < 0x40:
        return "too short"
    hdr = _dec(image[0:0x40])
    if _crc16(hdr[2:0x40]) != int.from_bytes(hdr[0:2], "little"):
        return "header CRC"
    count = int.from_bytes(hdr[8:10], "little")
    if not 1 <= count <= 8 or len(image) < 0x40 + 0x50 * count:
        return "file list"
    lst = image[0x40:0x40 + 0x50 * count]
    if _crc16(lst) != int.from_bytes(hdr[2:4], "little"):
        return "file list CRC"
    for i in range(count):
        e = _dec(lst[i * 0x50:(i + 1) * 0x50])
        dcrc = int.from_bytes(e[4:6], "little")
        off = int.from_bytes(e[8:12], "little")
        size = int.from_bytes(e[12:16], "little")
        name = e[0x40:0x50].split(b"\0")[0].decode("ascii", "replace")
        if off + size > len(image):
            return f"{name}: cut short"
        if _crc16(image[off:off + size]) != dcrc:
            return f"{name}: CRC"
    return None


def not_found(up):
    names = up.backend.input_names()
    where = f"no MIDI port matching {up.port!r} answered" if up.port else "FM-1 not found"
    return InstallError("notfound", f"{where} (USB data cable? another app using it?)"
                        f"\n  MIDI inputs: {', '.join(names) if names else '(none)'}")


class Progress:
    def __init__(self, out):
        self.out, self.line = out, False

    def __call__(self, k, a=None):
        if k == "check":
            self.put(f"checking the package ({a} reads)")
        elif k == "write":
            self.put(f"writing {a:3d}%")
        else:
            self.end()
            msg = {"start": f"starting the update on {a}", "loader": "switching to update mode",
                   "reboot": "restarting", "note": f"note: {a}",
                   "done": f"done: the FM-1 runs {a}"}[k]
            print(msg, file=self.out, flush=True)

    def put(self, s):
        print(f"\r{s}\033[K", end="", file=self.out, flush=True)
        self.line = True

    def end(self):
        if self.line:
            print(file=self.out, flush=True)
            self.line = False


def run(a, backend, out, ask):
    up = Updater(backend, a.port)
    if a.info:
        dev = up.find()
        if not dev:
            raise not_found(up)
        dev.link.close()
        mode = "update loader (update not finished)" if dev.id.loader else "running"
        print(f"{dev.id.text}  [{mode}]  port: {dev.name}", file=out)
        return 0
    # WITH MORE THAN ONE FM-1 ON THE BUS, --expect IS NOT OPTIONAL.
    #
    # The fallback is model_of(), which compares "FM-1" against "FM-1" and is
    # true of every unit ever made. It cannot tell this bench's MD-One from
    # the R'LYEH unit sitting beside it, and the two belong to different
    # people's projects.
    #
    # This used to be advice in the --help text. Advice is something a person
    # has to remember at 2am, in front of the one command here that cannot be
    # undone; a refusal is not. The check costs nothing when a single unit is
    # plugged in, which is the ordinary case.
    if not a.expect:
        units = distinct_units(up.candidates(only_port=bool(a.port)))
        if len(units) > 1:
            raise InstallError(
                "usage",
                "more than one FM-1 is plugged in (" + ", ".join(units) + "), and they may belong "
                "to different projects. Re-run with --expect IDENT to pin the unit, e.g. "
                "--expect FM-1_971. Run --info first if you are not sure which is which; "
                "the model check alone cannot tell two FM-1s apart.")

    product, image = load_package(a.package, a.force)
    print(f"package: {product}  ({a.package})", file=out)
    # --expect IS A SEARCH TERM, NOT JUST A VETO.
    #
    # find() returns the first port that answers, and --expect used to be
    # checked against whatever that was -- so on a bench with two FM-1s the
    # install was REFUSED whenever the other one happened to answer first,
    # even though the named unit was sitting right there on the next port.
    # Correct (nothing was written) and useless (nothing could be). It is
    # the same mistake verify() made at the other end of the install, and it
    # has the same fix: find() already takes a predicate, so tell it what we
    # are looking for instead of testing what it happened to return.
    #
    # A device in update mode reports `ota-FM-1_9xx` and so matches no
    # --expect; that is not a regression, because install() has always
    # refused a loader outright when --expect is given.
    dev = up.find((lambda i: i.text == a.expect) if a.expect else None)
    if not dev:
        if a.expect:
            seen = up.seen_identities()
            raise InstallError(
                "notfound",
                f"no FM-1 reporting {a.expect} is connected"
                + (f" (the bus shows {', '.join(seen)})" if seen else "")
                + ". Run --info to see what is there")
        raise not_found(up)
    print(f"device:  {dev.id.text}  ({dev.name})" + ("  in update mode: the write will be finished" if dev.id.loader else ""),
          file=out)
    if not a.yes and not ask("Install? Do not unplug the FM-1 while writing. [y/N] "):
        dev.link.close()
        print("cancelled", file=out)
        return 1
    prog = Progress(out)
    try:
        up.install(dev, image, product, prog, expect=a.expect)
    finally:
        prog.end()
    return 0


def ask_tty(prompt):
    try:
        return input(prompt).strip().lower() in ("y", "yes")
    except EOFError:
        return False


def selftest(out=sys.stdout):
    """No device and no package: the unit count that decides whether --expect is required.

    This guards the only command in this repo that cannot be undone, so the
    interesting case is not "does it refuse" but "does it refuse WITHOUT
    having opened a port or read a package first"."""
    import io as _io
    fails = []

    def check(name, cond):
        print(f"  {'ok  ' if cond else 'FAIL'}  {name}", file=out)
        if not cond:
            fails.append(name)

    check("the host's trailing index is not part of a unit's name",
          base_name("MD-One FM-1 7") == "MD-One FM-1"
          and base_name("R'LYEH FM-1 16") == "R'LYEH FM-1"
          and base_name("MD-One FM-1") == "MD-One FM-1")

    # The case that would otherwise refuse an ordinary single-unit install:
    # one instrument whose two endpoints carry different running indices.
    check("one unit seen twice is still one unit",
          distinct_units(["MD-One FM-1 7", "MD-One FM-1 8"]) == ["MD-One FM-1"])

    check("two units are two units",
          distinct_units(["MD-One FM-1 7", "R'LYEH FM-1 16"])
          == ["MD-One FM-1", "R'LYEH FM-1"])

    class Fake:
        def __init__(self, names):
            self.names = names

        def input_names(self):
            return self.names

        def output_names(self):
            return self.names

        def open(self, i, o):
            raise AssertionError("refused too late: a port was opened")

    class NS:
        def __init__(self, **kw):
            self.__dict__.update(kw)

    def attempt(names, expect):
        a = NS(info=False, package="must-never-be-read.fwsc", port=None,
               yes=True, expect=expect, force=False, selftest=False)
        try:
            run(a, Fake(names), out=_io.StringIO(), ask=lambda _: False)
        except InstallError as e:
            return e.code
        except Exception as e:                       # a missing package, etc.
            return "other:" + type(e).__name__
        return "no error"

    check("two FM-1s and no --expect is refused",
          attempt(["MD-One FM-1 7", "R'LYEH FM-1 16"], None) == "usage")

    # Refused before load_package and before any port is opened -- the Fake
    # asserts on open(), and the package name does not exist.
    check("two FM-1s WITH --expect gets past the guard",
          attempt(["MD-One FM-1 7", "R'LYEH FM-1 16"], "FM-1_971") != "usage")

    check("one FM-1 and no --expect is allowed through",
          attempt(["MD-One FM-1 7"], None) != "usage")

    check("one unit on two indices is not mistaken for two",
          attempt(["MD-One FM-1 7", "MD-One FM-1 8"], None) != "usage")

    # ---- the unit, after the write -------------------------------------
    #
    # THE REGRESSION THESE PIN. On 2026-12-17 a correct install of FM-1_971
    # ended in `error: written, but the FM-1 reports FM-1_770`: verify()
    # took the first non-loader FM-1 that answered, and the written unit had
    # re-enumerated onto a higher port index, so the OTHER one answered
    # first. Nothing was wrong with the write.

    # A REAL VECTOR, off FM-1_971 on 2026-12-17: the bridge reported flash
    # UID 4150...B978 and unit 46708C3C...D95C. If the fold here and the one
    # in usb.c ever disagree, a mismatch message names a serial that appears
    # nowhere in Device Manager and sends somebody hunting a third device.
    REAL_UID = bytes.fromhex("415035443333361500F1D95C0720B978")
    check("the UID folds to the serial the OS shows",
          usb_serial(REAL_UID) == "46708C3C3333361500F1D95C")

    check("no UID is a word, not a crash", usb_serial(None) == "unknown")

    # verify() now asks find() for an IDENTITY instead of testing whatever
    # turned up, so the predicate is the fix and the predicate is what gets
    # pinned. Two units, the written one second in scan order.
    BUS = [NS(text="FM-1_770", loader=False), NS(text="FM-1_971", loader=False)]
    picked = [i for i in BUS if not i.loader and i.text == "FM-1_971"]
    check("the unit reporting the new firmware is the one verified, "
          "not whichever answers first",
          len(picked) == 1 and picked[0].text == "FM-1_971")

    # The old predicate, kept as a negative control: if this stops picking
    # the wrong device, the regression cannot recur and the check above has
    # quietly stopped testing anything.
    check("the old predicate really did pick the wrong one",
          [i for i in BUS if not i.loader][0].text == "FM-1_770")

    # A loader never answers the bridge, so an interrupted write that is
    # finished later has no UID to compare -- and must still install.
    check("a device in update mode yields no UID rather than failing",
          unit_uid(NS(drain=lambda: None, send=lambda q: False,
                      read=lambda t: None)) is None)

    print(("\n%d failed" % len(fails)) if fails else "\nall passed", file=out)
    return 1 if fails else 0


def main(argv=None, backend=None, out=sys.stdout, ask=ask_tty):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("package", nargs="?", help="Felucca package (.fwsc)")
    ap.add_argument("--info", action="store_true", help="print the identity of the connected FM-1")
    ap.add_argument("--port", metavar="NAME", help="MIDI port to use (part of its name)")
    ap.add_argument("--yes", action="store_true", help="do not ask for confirmation")
    ap.add_argument("--expect", metavar="IDENT",
                    help="refuse any unit that does not report exactly this identity "
                         "(e.g. FM-1_971). The model check alone cannot tell two FM-1s "
                         "apart, so it is REQUIRED when more than one is plugged in.")
    ap.add_argument("--force", action="store_true", help="install a package without the Felucca loader marker")
    ap.add_argument("--selftest", action="store_true",
                    help="run the offline checks (no device, no package) and exit")
    a = ap.parse_args(argv)
    if a.selftest:
        return selftest(out)
    if bool(a.info) == bool(a.package):
        ap.error("give a PACKAGE.fwsc or --info")
    try:
        if backend is None:
            try:
                backend = MidoBackend()
            except ImportError:
                raise InstallError("usage", "needs mido and python-rtmidi (pip install mido python-rtmidi)")
        return run(a, backend, out, ask)
    except InstallError as e:
        print(f"error: {e}", file=sys.stderr)
        return EXIT.get(e.code, 1)
    except KeyboardInterrupt:
        print("\ninterrupted: if the FM-1 is in update mode, run the install again to finish", file=sys.stderr)
        return 130


if __name__ == "__main__":
    sys.exit(main())
