#!/usr/bin/env python3
"""Rebuild the voice CC map from fm1_params.h, same rule as fm1_ccmap_build."""
import re, os
H = r"C:\temp\GitHub\fm1-laboratory\dsp\engine\fm1_params.h"
src = open(H, encoding="utf-8", errors="replace").read()


def syms(term):
    i = src.index("\n    " + term + "\n};")
    j = src.rindex("enum {", 0, i)
    body = re.sub(r"/\*.*?\*/", "", src[j + 6:i], flags=re.S)
    out, nxt = [], 0
    for tok in body.replace("\n", " ").split(","):
        tok = tok.strip()
        if not tok:
            continue
        if "=" in tok:
            tok, val = tok.split("=", 1)
            nxt, tok = int(val.strip(), 0), tok.strip()
        out.append((nxt, tok))
        nxt += 1
    return out


order = syms("NPARAM")
pdef = re.search(r"FM1_PDEF\[NPARAM\](.*?)\n\};", src, re.S).group(1)
rows = {}
for m in re.finditer(r"\[\s*([A-Za-z0-9_]+)\s*\]\s*=\s*\{(.*?)\}", pdef, re.S):
    sym, body = m.group(1), m.group(2)
    name = re.search(r'"([^"]*)"', body).group(1)
    parts = [p.strip() for p in body.split(",")]
    rows[sym] = (name, parts[-1])

voice = [0] * 128
nxt = 20
cc_of = {}
for idx, sym in order:
    if sym not in rows:
        continue
    name, ccs = rows[sym]
    cc = int(ccs) if ccs.isdigit() else 0
    if cc == 0:
        while nxt < 128 and voice[nxt]:
            nxt += 1
        cc, nxt = nxt, nxt + 1
    if cc < 128:
        voice[cc] = idx + 1
        cc_of[name] = cc

if __name__ == "__main__":
    import sys
    want = sys.argv[1:] or sorted(cc_of)
    for w in want:
        print("%-12s CC %s" % (w, cc_of.get(w)))
