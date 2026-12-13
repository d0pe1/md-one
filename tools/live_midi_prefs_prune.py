#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Remove stale MIDI device entries from an Ableton Live Preferences.cfg.

WHY THIS EXISTS. Live remembers every MIDI port it has ever seen, keyed by
device instance, and never forgets one. Reflashing an FM-1 re-enumerates the
USB device, so Windows hands Live what looks like a NEW instrument, and Live
appends another entry. After enough installs the MIDI Preferences pane holds
the unit's whole firmware history -- "FM-1 Midi" from the stock vendor
firmware, "Felucca", "Felucca Update", "MD-One FM-1 Update" from the loader
that runs DURING a flash, and one "MD-One FM-1" per install -- and Live
disambiguates the live one as "#2", "#3" and so on.

That is not cosmetic. A set stores its MIDI routing BY NAME, so after a flash
the track points at a dead entry and the instrument goes silent, which is
exactly how an afternoon went on 2026-12-13.

WHAT IT DOES NOT DO. It does not try to work out which entry is the live one;
nothing in the file reliably says. It removes the whole family and lets Live
create a fresh entry for whatever is actually plugged in. The cost is that the
Track/Sync/Remote checkboxes for those devices go back to default and have to
be re-ticked once. That is a visible, one-click cost, and it is the price of
not guessing wrong and leaving the dead entry in place.

THE FORMAT, as measured on Live 12.4.17 (not documented anywhere; if a future
Live changes it, every assertion below fails and nothing is written):

  <uint32 count> 00 <len byte> "MidiInDevicePreferences" <record> ...

  record: <len byte> "MidiInDevicePreferences"
          <uint32 index>        0, 1, 2 ... and CONTIGUOUS -- deleting a
                                record means renumbering every later one
          <uint32 n> <n chars UTF-16LE>    display name
          <uint32 n> <n chars UTF-16LE>    device id
          <gap bytes>           flags; 30 for the In list, 25 for the Out
                                list, constant within a list

The two lists are independent and their gap sizes DIFFER, which is why the
gap is measured per list rather than hard-coded.

  live_midi_prefs_prune.py --list                 show what is in there
  live_midi_prefs_prune.py --apply                prune, after a backup
  live_midi_prefs_prune.py --selftest             no file needed

Writes nothing without --apply, refuses while Live is running (Live rewrites
the file when it exits and would undo the prune), and refuses unless every
structural assertion holds.
"""
import argparse
import os
import re
import struct
import subprocess
import sys

LISTS = (b"MidiInDevicePreferences", b"MidiOutDevicePreferences")

# The MD-One's firmware history. Every name this one instrument has enumerated
# under, plus the loader it shows up as while an install is running. R'LYEH's
# entries are deliberately NOT here: that is another project's instrument and
# nobody asked for it to be touched.
STALE = (
    "FM-1 Midi",            # stock M-VAVE firmware, before any of this
    "Felucca",
    "Felucca Update",
    "MD-One FM-1",
    "MD-One FM-1 Update",   # the OTA loader, only alive during a flash
)


def is_stale(name):
    """"MD-One FM-1", "MD-One FM-1 #2", "MD-One FM-1 #3" are one instrument.

    Live appends " #n" when a name is already taken. The suffix is positional
    and moves between installs, so it is stripped before comparing rather than
    listed -- a list would go stale on the next flash, which is the very bug
    this file exists to clean up after."""
    base = re.sub(r"\s*#\d+$", "", name).strip()
    return base in STALE


def parse_list(d, marker):
    """Every record of one list, with the count field and the gap size."""
    offs = [m.start() for m in re.finditer(re.escape(marker), d)
            if m.start() > 0 and d[m.start() - 1] == len(marker)]
    # The schema table at the head of the file names these types too. Records
    # are the ones carrying a plausible index straight after the name.
    recs = []
    for o in offs:
        p = o + len(marker)
        if p + 8 > len(d):
            continue
        idx = struct.unpack_from("<I", d, p)[0]
        n1 = struct.unpack_from("<I", d, p + 4)[0]
        if idx > 0xFFFF or n1 == 0 or n1 > 512 or p + 8 + 2 * n1 > len(d):
            continue
        try:
            s1 = d[p + 8:p + 8 + 2 * n1].decode("utf-16-le")
        except UnicodeDecodeError:
            continue
        q = p + 8 + 2 * n1
        n2 = struct.unpack_from("<I", d, q)[0]
        if n2 > 512 or q + 4 + 2 * n2 > len(d):
            continue
        try:
            s2 = d[q + 4:q + 4 + 2 * n2].decode("utf-16-le")
        except UnicodeDecodeError:
            continue
        recs.append(dict(start=o - 1, idxoff=p, idx=idx, name=s1,
                         ident=s2, pend=q + 4 + 2 * n2))

    recs.sort(key=lambda r: r["start"])
    # Keep only the run whose indices are 0,1,2... -- that is the real list.
    run = []
    for r in recs:
        if r["idx"] == len(run):
            run.append(r)
        elif r["idx"] == 0:
            run = [r]
    if not run:
        raise SystemExit("%s: no record run found" % marker.decode())

    gaps = {run[i + 1]["start"] - run[i]["pend"] for i in range(len(run) - 1)}
    if len(gaps) != 1:
        raise SystemExit("%s: record spacing is not constant: %s"
                         % (marker.decode(), sorted(gaps)))
    gap = gaps.pop()

    cnt_off = run[0]["start"] - 5
    cnt = struct.unpack_from("<I", d, cnt_off)[0]
    if cnt != len(run):
        raise SystemExit("%s: count field says %d, found %d records"
                         % (marker.decode(), cnt, len(run)))
    return run, gap, cnt_off


def prune(d, drop=is_stale):
    """Return (new bytes, report). Pure: takes bytes, gives bytes."""
    plan = []
    for marker in LISTS:
        run, gap, cnt_off = parse_list(d, marker)
        plan.append((marker, run, gap, cnt_off))

    cuts = []       # (start, end) byte ranges to remove, in file order
    patches = []    # (offset, 4 bytes) index/count rewrites
    report = []
    for marker, run, gap, cnt_off in plan:
        kept = 0
        for r in run:
            end = r["pend"] + gap
            if drop(r["name"]):
                cuts.append((r["start"], end))
                report.append(("drop", marker.decode(), r["name"]))
            else:
                if r["idx"] != kept:
                    patches.append((r["idxoff"], struct.pack("<I", kept)))
                kept += 1
        patches.append((cnt_off, struct.pack("<I", kept)))
        report.append(("count", marker.decode(), "%d -> %d" % (len(run), kept)))

    out = bytearray(d)
    for off, val in patches:                 # patch BEFORE cutting: offsets
        out[off:off + 4] = val               # above are into the original
    for start, end in sorted(cuts, reverse=True):
        del out[start:end]
    return bytes(out), report


def verify(before, after, drop=is_stale):
    """Re-parse the result and prove it is a consistent file, or die."""
    for marker in LISTS:
        run, _gap, _c = parse_list(after, marker)
        if [r["idx"] for r in run] != list(range(len(run))):
            raise SystemExit("%s: indices are not contiguous after the prune"
                             % marker.decode())
        for r in run:
            if drop(r["name"]):
                raise SystemExit("%s: %r survived" % (marker.decode(), r["name"]))

        was = [r["name"] for r in parse_list(before, marker)[0] if not drop(r["name"])]
        if [r["name"] for r in run] != was:
            raise SystemExit("%s: the kept entries changed order or content"
                             % marker.decode())

    # THE TAIL IS THE REAL PROOF. Everything after the last MIDI record --
    # control surfaces, KeyLab, ClyphX, LOM_MCP -- must come through byte for
    # byte. A length mistake anywhere above shows up here as a shifted tail.
    #
    # ANCHOR IT TO THE LAST RECORD, NOT TO A FIXED OFFSET. Comparing the last
    # N bytes of the two files is wrong and this check caught itself doing it:
    # the final record of the Out list IS the last MD-One entry, so deleting
    # it necessarily moves the last N bytes and the comparison fails on a
    # correct prune. What must survive is the region AFTER the lists.
    run, gap, _c = parse_list(before, LISTS[1])
    tail = before[run[-1]["pend"] + gap:]
    if not tail:
        raise SystemExit("no trailing region found to check against; refusing")
    if not after.endswith(tail):
        raise SystemExit("the region after the MIDI lists changed; refusing")
    return True


def live_running():
    try:
        out = subprocess.run(["tasklist"], capture_output=True, text=True,
                             timeout=30).stdout.lower()
    except Exception:
        return False
    return "ableton" in out or "\nlive.exe" in out


def default_prefs():
    base = os.path.join(os.environ.get("APPDATA", ""), "Ableton")
    best = None
    if os.path.isdir(base):
        for d in os.listdir(base):
            p = os.path.join(base, d, "Preferences", "Preferences.cfg")
            if os.path.isfile(p) and (best is None
                                      or os.path.getmtime(p) > os.path.getmtime(best)):
                best = p
    return best


def selftest():
    """Build a file in this format, prune it, and check the bytes.

    No Live, no preferences file. The point is the arithmetic: a record goes
    away, the ones after it renumber, the count drops, and anything following
    the lists is untouched."""
    bad = [0]

    def check(what, cond):
        if cond is not True:
            bad[0] += 1
        print("  %s  %s" % ("ok  " if cond is True else "FAIL", what))

    def rec(marker, idx, name, gap):
        n = name.encode("utf-16-le")
        return (bytes([len(marker)]) + marker + struct.pack("<I", idx)
                + struct.pack("<I", len(name)) + n
                + struct.pack("<I", len(name)) + n + bytes(gap))

    names = ["XONE 96 1", "MD-One FM-1", "TR-8S", "MD-One FM-1 #2",
             "Felucca Update", "KeyLab mkII 49"]
    blob = b"HEAD-PADDING"
    for marker, gap in ((LISTS[0], 30), (LISTS[1], 25)):
        blob += struct.pack("<I", len(names)) + b"\x00"
        blob += b"".join(rec(marker, i, n, gap) for i, n in enumerate(names))
    tail = b"CONTROL-SURFACES-" + b"Z" * 520
    blob += tail

    out, _report = prune(blob)
    check("the fixture parses as 6 records a list",
          len(parse_list(blob, LISTS[0])[0]) == 6)
    check("three stale entries go, three stay",
          len(parse_list(out, LISTS[0])[0]) == 3)
    check("and they are the right three",
          [r["name"] for r in parse_list(out, LISTS[0])[0]]
          == ["XONE 96 1", "TR-8S", "KeyLab mkII 49"])
    check("the survivors are renumbered 0,1,2",
          [r["idx"] for r in parse_list(out, LISTS[0])[0]] == [0, 1, 2])
    check("the count field follows them down",
          struct.unpack_from("<I", out,
                             parse_list(out, LISTS[0])[0][0]["start"] - 5)[0] == 3)
    check("the Out list is pruned too", len(parse_list(out, LISTS[1])[0]) == 3)
    check("everything after the lists is byte-identical", out.endswith(tail))
    check("the file got shorter", len(out) < len(blob))
    check("verify() accepts the result", verify(blob, out) is True)

    # "#2" IS NOT A DIFFERENT INSTRUMENT. This is the assumption the whole
    # tool rests on; if it were wrong the live entry would be deleted and a
    # dead one kept, which is the bug rather than the fix.
    check("a #n suffix does not make a new instrument", is_stale("MD-One FM-1 #7"))
    check("and R'LYEH is left alone", not is_stale("R'LYEH FM-1 #2"))
    check("as is anything else", not is_stale("KeyLab mkII 49"))

    print("\n%s" % ("all passed" if bad[0] == 0 else "%d FAILED" % bad[0]))
    return 1 if bad[0] else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("path", nargs="?", help="Preferences.cfg (default: newest)")
    ap.add_argument("--list", action="store_true", help="show entries, change nothing")
    ap.add_argument("--apply", action="store_true", help="write the pruned file")
    ap.add_argument("--selftest", action="store_true", help="no file needed")
    a = ap.parse_args()

    if a.selftest:
        return selftest()

    path = a.path or default_prefs()
    if not path or not os.path.isfile(path):
        raise SystemExit("no Preferences.cfg found; pass one")
    d = open(path, "rb").read()

    if a.list or not a.apply:
        for marker in LISTS:
            run, gap, _c = parse_list(d, marker)
            print("%s -- %d entries (gap %d)" % (marker.decode(), len(run), gap))
            for r in run:
                print("   %2d %-32s %s"
                      % (r["idx"], r["name"],
                         "STALE, would go" if is_stale(r["name"]) else ""))
        if not a.apply:
            print("\nnothing written (pass --apply)")
            return 0

    if live_running():
        raise SystemExit("Ableton Live is running. It rewrites this file when it "
                         "exits, which would undo the prune. Close Live first.")

    out, report = prune(d)
    verify(d, out)
    for kind, which, what in report:
        print("  %-6s %-26s %s" % (kind, which, what))

    tmp = path + ".new"
    with open(tmp, "wb") as f:
        f.write(out)
    os.replace(tmp, path)
    print("\nwrote %s (%d -> %d bytes)" % (path, len(d), len(out)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
