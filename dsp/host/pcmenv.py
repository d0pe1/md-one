#!/usr/bin/env python3
"""RMS of raw interleaved int16 stereo, in 100 ms slices.

Answers "does it start silent and come up, or is it loud from sample 0" --
which is the difference between a boot patch that sounds and something else
making the noise.
"""
import sys
import wave
import math

path = sys.argv[1]
# THE RATE COMES FROM THE FILE. It was hardcoded to 44100, which is right
# for our renders and wrong for every 96 kHz reference -- so the time axis
# was out by 2.177x on exactly the files being compared against, and a bell
# whose decay MATCHED looked like one that died early.
with wave.open(path, "rb") as _w:
    rate = _w.getframerate()
    nch = _w.getnchannels()
    raw = _w.readframes(_w.getnframes())
s = [int.from_bytes(raw[i:i + 2], "little", signed=True)
     for i in range(0, len(raw), 2)]
L = s[0::2] if nch == 2 else s
step = rate // 10
print(f"{len(L)} frames @ {rate} Hz = {len(L)/rate:.2f} s")
for i in range(0, len(L), step):
    w = L[i:i + step]
    if not w:
        break
    r = math.sqrt(sum(v * v for v in w) / len(w))
    pk = max(abs(v) for v in w)
    db = 20 * math.log10(r / 32768) if r > 0 else -999
    bar = "#" * int(max(0, (db + 90) / 3))
    print(f"  {i/rate:5.2f}s  rms {r:8.1f} ({db:7.1f} dB)  peak {pk:6d}  {bar}")
