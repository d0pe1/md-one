#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Check the documentation against the code it describes.

  fm1_doc_check.py              check the repository, exit 1 on drift
  fm1_doc_check.py --list       print what it derived, then check
  fm1_doc_check.py --selftest   exercise the matchers on synthetic text

WHY THIS EXISTS.

On 2026-12-20, with the repository public, CAPABILITIES.md line 21 said the
patch format was "719 bytes, magic 0xEC". The format had moved twice since --
to 723 bytes at 0xED, then to 0xEE. Line 261 of the same file said:

    **The chain ends at `ec` (719 bytes).** Any document or agent describing
    709 B / `0xEB` ... is reading from an earlier state of the world.

That sentence was written to settle staleness, and had itself become the
stale document. Four other files disagreed with it and with each other, and
the gate count appeared as 10, 18, 19 and 25 in four places while the gate
actually reported 33.

None of that was carelessness. It is what happens when a fact that changes is
TYPED rather than DERIVED: the code moves and the prose has no way to know.
This tool closes that gap for the handful of facts that actually churn.

WHAT IT CHECKS, AND WHAT IT DELIBERATELY DOES NOT.

It checks four things, each chosen because it has a single machine-readable
source of truth and has already drifted at least once:

  1. the patch image size, computed the way the firmware computes it
  2. the patch magic, read from the #define
  3. the migration chain, read from the filenames on disk
  4. relative links, resolved against the filesystem

It does NOT try to verify prose about DSP behaviour. A claim like "the comb
rings for 300 ms" cannot be checked by grepping, and a tool that pretended
otherwise would produce confident nonsense. Those claims belong to the probes
under dsp/host/ and dsp/target/, which measure rather than assert.

THE ESCAPE HATCH, AND WHY IT IS NARROW.

A history section must be able to say "719 bytes" without failing the gate --
the migration chain is exactly a record of superseded formats. A line
containing

    <!-- doc-check: history -->

is exempt, and a file with that marker in its first 40 lines is exempt whole.
The marker is deliberately ugly and deliberately not called "ignore": it
asserts that the surrounding text is about the past, which is a claim a reader
can check, rather than silencing an inconvenient failure.
"""
import os
import re
import subprocess
import sys

# The documents contain en-dashes, arrows and box drawing. A Windows console is
# cp1252 and raises on them, which would make this checker die on the very
# files it exists to read. Degrade the OUTPUT; never degrade the check.
if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MARK = "doc-check: history"

# Every patch magic this project has shipped. The current one is derived; the
# others are legitimate only inside a marked history.
KNOWN_MAGIC = ["0xE7", "0xE8", "0xEA", "0xEB", "0xEC", "0xED", "0xEE"]

# Every patch image size this project has shipped.
KNOWN_SIZES = {691, 699, 709, 719, 723}

SIZE_RE = re.compile(r"\b(\d{3})\s*(?:B\b|bytes)")
MAGIC_RE = re.compile(r"0x[Ee][0-9A-Fa-f]\b")
# "33 passed", "18 checks", "19/19 checks" -- a count of gate checks, which
# changes whenever anybody adds one and which no document can keep current.
COUNT_RE = re.compile(
    r"\b\d+\s+passed\b|\b\d+\s+checks?\b|\b\d+/\d+\s+checks?\b", re.I)
# "328 globals". The global parameter table grows whenever a control is added,
# and several documents quote its size as a fact about the protocol.
GLOBALS_RE = re.compile(r"\b(\d{3})\s+globals\b", re.I)


def _read(rel):
    with open(os.path.join(ROOT, rel), "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def _define(text, name):
    m = re.search(r"^#define\s+%s\s+(0x[0-9A-Fa-f]+|\d+)" % re.escape(name),
                  text, re.M)
    if not m:
        raise SystemExit("fm1_doc_check: cannot find #define %s" % name)
    return int(m.group(1), 0)


# Which DSP document describes which FX type. Only these are checked against
# the slot table; a document covering something that is not a rack type (the
# voice filter, the comb) has no row here and is skipped.
DOC_FX = {
    "docs/dsp/DELAY.md": "DELAY",
    "docs/dsp/REVERB.md": "REVERB",
    "docs/dsp/CHORUS.md": "CHORUS",
    "docs/dsp/BITCRUSH.md": "CRUSH",
    "docs/dsp/WIDTH.md": "WIDTH",
}

# "| 4 | SPREAD | ..." -- a table row that places a named control at a slot.
SLOT_ROW_RE = re.compile(r"^\|\s*(\d{1,2})\s*\|\s*`?([A-Z][A-Z0-9_]{1,7})`?\s*\|")


def fx_slot_names():
    """{type: {slot: NAME}} from FM1_FX_PN -- the table the device reads."""
    s = _read("dsp/engine/fm1_route.h")
    blk = s[s.index("FM1_FX_PN["):]
    blk = blk[:blk.index("};")]
    out = {}
    for name, body in re.findall(r"/\*\s*(\w+)\s*\*/\s*FXP\((.*?)\)", blk, re.S):
        names = [t.strip().strip('"') for t in body.replace("\n", " ").split(",")]
        out[name] = {i: n for i, n in enumerate(names) if n and n != "----"}
    return out


def check_slot_tables(bad):
    """A control that EXISTS must be documented at the slot it exists at.

    This is the error that prompted the whole tool and then survived it:
    DELAY.md placed SYNC at slot 12 for as long as SYNC has existed at slot 5,
    and HICUT at slot 3 where the build has DAMP. Neither is a number the
    other checks can see.

    Only a name the build actually HAS is checked. A document is entitled to
    propose controls that do not exist -- DELAY.md's DETUNE, LOCUT and FREEZE
    are a design, and a design is not a lie -- so an unknown name is skipped
    rather than flagged. What is not allowed is placing a REAL control at the
    wrong number, because a reader cannot tell that from a proposal.

    AND ONLY A TABLE THAT CLAIMS TO BE NUMBERING SLOTS. The first version of
    this check reported all eight of REVERB.md's controls as misplaced. They
    are not: that table is headed `| # | Name |` and numbers its ROWS from
    one, so MIX is row 1 and slot 0. The check now fires only where the first
    column is actually called `slot`, which is what DELAY.md's says. A
    checker that reports a true table as wrong gets switched off, and then it
    protects nothing.
    """
    table = fx_slot_names()
    for rel, fx in DOC_FX.items():
        slots = table.get(fx)
        if not slots:
            continue
        where = {n: i for i, n in slots.items()}
        try:
            lines = _read(rel).split("\n")
        except OSError:
            continue
        if any(MARK in l for l in lines[:40]):
            continue
        in_slot_table = False
        for n, line in enumerate(lines, 1):
            stripped = line.strip()
            if stripped.startswith("|"):
                head = stripped.split("|")[1].strip().lower() if "|" in stripped[1:] else ""
                if head in ("slot", "slot #", "#slot"):
                    in_slot_table = True
                    continue
            elif not stripped:
                in_slot_table = False
            if not in_slot_table or MARK in line:
                continue
            m = SLOT_ROW_RE.match(stripped)
            if not m:
                continue
            slot, name = int(m.group(1)), m.group(2)
            if name in where and where[name] != slot:
                bad.append((rel, n,
                            "%s is slot %d on %s, documented at %d"
                            % (name, where[name], fx, slot), line.strip()))


def derive():
    """Read the facts out of the code, the way the firmware computes them."""
    drone_c = _read("firmware/firmware/src/drone.c")
    drone_h = _read("dsp/engine/fm1_drone_c.h")

    magic = _define(drone_c, "PATCH_MAGIC")
    nv = _define(drone_h, "FD_VOICES")
    nparam = _define(drone_h, "FD_NPARAM")
    ngparam = _define(drone_h, "FD_NGPARAM")

    # patch_t, firmware/firmware/src/drone.c:697 --
    #   magic, note[NV], on[NV], p[NV][FD_NPARAM], g[FD_NGPARAM],
    #   fine[NV][FD_NPARAM]
    size = 1 + nv + nv + nv * nparam + ngparam + nv * nparam

    chain = sorted(
        f[len("fm1_patch_"):-len(".py")]
        for f in os.listdir(os.path.join(ROOT, "tools"))
        if re.fullmatch(r"fm1_patch_[0-9a-f]{2}_to_[0-9a-f]{2}\.py", f)
    )
    return {
        "magic": "0x%02X" % magic,
        "size": size,
        "nv": nv,
        "nparam": nparam,
        "ngparam": ngparam,
        "chain": chain,
    }


def md_files():
    """Tracked markdown only: untracked scratch is not the public face."""
    out = subprocess.run(["git", "-C", ROOT, "ls-files", "*.md"],
                         capture_output=True, text=True)
    if out.returncode != 0:
        raise SystemExit("fm1_doc_check: git ls-files failed")
    return [p for p in out.stdout.split("\n") if p.strip()]


def scan_line(line, stale_sizes, stale_magic, current):
    """Return a list of reasons this line disagrees with the code."""
    out = []
    for m in SIZE_RE.finditer(line):
        if int(m.group(1)) in stale_sizes:
            out.append("patch size %s, current is %d" % (m.group(1), current["size"]))
    for m in MAGIC_RE.finditer(line):
        if m.group(0).lower() in stale_magic:
            out.append("patch magic %s, current is %s"
                       % (m.group(0), current["magic"]))
    m = COUNT_RE.search(line)
    if m:
        out.append("hardcoded gate count %r -- say 'the gate'" % m.group(0).strip())
    for m in GLOBALS_RE.finditer(line):
        # Only a claim about the TOTAL can be stale. "the first 109 globals" is
        # a true statement about the legacy channel-16 map's limit, and "189
        # globals above the LFO block" is a true statement about one migration.
        # Flagging either would teach people to ignore this tool.
        pre = line[:m.start()].rstrip().lower()
        post = line[m.end():].lstrip().lower()
        if pre.endswith("first") or post.startswith("above"):
            continue
        if int(m.group(1)) != current["ngparam"]:
            out.append("%s globals, current is %d"
                       % (m.group(1), current["ngparam"]))
    return out


def check(facts):
    bad = []
    stale_sizes = KNOWN_SIZES - {facts["size"]}
    stale_magic = set(m.lower() for m in KNOWN_MAGIC) - {facts["magic"].lower()}

    for rel in md_files():
        try:
            text = _read(rel)
        except OSError:
            continue
        lines = text.split("\n")
        if any(MARK in l for l in lines[:40]):
            continue

        for n, line in enumerate(lines, 1):
            if MARK in line:
                continue
            for why in scan_line(line, stale_sizes, stale_magic, facts):
                bad.append((rel, n, why, line.strip()))

        # relative links that go nowhere
        for m in re.finditer(r"\[[^\]]*\]\(([^)]+)\)", text):
            target = m.group(1).split("#")[0].strip()
            if not target or re.match(r"^(https?:|mailto:|#)", target):
                continue
            base = os.path.dirname(os.path.join(ROOT, rel))
            if not os.path.exists(os.path.normpath(os.path.join(base, target))):
                n = text[:m.start()].count("\n") + 1
                bad.append((rel, n, "dead link -> %s" % target, m.group(0)))

        # the migration chain, as documented vs. as present on disk. Only where
        # a document is clearly enumerating the whole chain (three or more),
        # not where one converter is mentioned in passing.
        named = set(re.findall(r"fm1_patch_([0-9a-f]{2}_to_[0-9a-f]{2})", text))
        if len(named) >= 3:
            missing = [c for c in facts["chain"] if c not in named]
            if missing:
                bad.append((rel, 0,
                            "migration chain omits %s" % ", ".join(missing),
                            "names %d of %d" % (len(named), len(facts["chain"]))))

    check_slot_tables(bad)
    return bad


# (line, should_flag) -- the matchers are the whole tool, so they are the
# thing worth testing. The last two are the cases that would make it useless:
# a tool that cannot be quieted on a history line gets disabled, and one that
# flags every three-digit number gets ignored.
SELFTEST = [
    ("The patch is 719 bytes long.", True),
    ("The patch is 723 bytes long.", False),
    ("magic `0xEC`", True),
    ("magic `0xEE`", False),
    ("the gate reports 33 passed", True),
    ("18 checks; must be green", True),
    ("Verified: 19/19 checks", True),
    ("the gate is green", False),
    ("719 bytes <!-- doc-check: history -->", False),
    ("a 256-byte settings sector", False),
    ("proto 1, 3 voices x 64 params, 328 globals", True),
    ("proto 1, 3 voices x 64 params, 332 globals", False),
    ("all 312 globals are addressed across the pages", True),
    ("it duplicates the first 109 globals", False),
    ("all 189 globals above the LFO block slide up by four", False),
]


def selftest():
    facts = {"magic": "0xEE", "size": 723, "ngparam": 332}
    stale_sizes = KNOWN_SIZES - {723}
    stale_magic = set(m.lower() for m in KNOWN_MAGIC) - {"0xee"}
    ok = True
    for line, want in SELFTEST:
        got = False if MARK in line else bool(
            scan_line(line, stale_sizes, stale_magic, facts))
        if got != want:
            print("  selftest FAIL: %r flagged=%s want=%s" % (line, got, want))
            ok = False
    print("  %d matcher cases, %s"
          % (len(SELFTEST), "all correct" if ok else "FAILED"))
    return 0 if ok else 1


def main():
    args = sys.argv[1:]
    if "--selftest" in args:
        return selftest()

    facts = derive()
    if "--list" in args:
        print("derived from the code:")
        print("  PATCH_MAGIC      %s   (firmware/firmware/src/drone.c)"
              % facts["magic"])
        print("  patch image      %d bytes = 1 + %d + %d + %d*%d + %d + %d*%d"
              % (facts["size"], facts["nv"], facts["nv"], facts["nv"],
                 facts["nparam"], facts["ngparam"], facts["nv"],
                 facts["nparam"]))
        print("  globals          %d" % facts["ngparam"])
        print("  migration chain  %s" % " -> ".join(facts["chain"]))
        print()

    bad = check(facts)
    if not bad:
        print("docs agree with the code (%s, %d bytes, %d converters)"
              % (facts["magic"], facts["size"], len(facts["chain"])))
        return 0

    for rel, n, why, ctx in bad:
        where = "%s:%d" % (rel, n) if n else rel
        print("  %-44s %s" % (where, why))
        if ctx:
            print("  %-44s   %s" % ("", ctx[:96]))
    print("\n%d drift(s)" % len(bad))
    return 1


if __name__ == "__main__":
    sys.exit(main())
