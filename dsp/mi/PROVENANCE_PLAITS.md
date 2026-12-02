# Vendored Mutable Instruments Plaits source

Upstream: https://github.com/pichenettes/eurorack
Commit:   f4cfa7697095a28d292bff758beb51deb49b5a86
Vendored: 2026-12-02 (UTC)
Licence:  MIT, (c) Emilie Gillet -- header retained in every file

The STRING path only. See `scripts/vendor-plaits.sh` for why this
is nine files rather than the whole engine, and why it takes
`StringVoice` rather than `StringEngine`.

Digests are of the **LF-normalised** content, not of upstream's raw
bytes. Half of stmlib ships with CRLF line endings and this
repository's `.gitattributes` normalises everything to LF on commit,
so a raw `sha256sum` of upstream would never match what anyone can
check after a clone. Stripping CR first makes the digest reproducible
on both sides, which is the only thing it is for.

| File | SHA-256 (LF) |
| --- | --- |
| `plaits/dsp/dsp.h` | `04704c25b718b60e…` |
| `plaits/dsp/engine/engine.h` | `c31fa0ad1585c4ff…` |
| `plaits/dsp/noise/dust.h` | `2adb64c7368c5a45…` |
| `plaits/dsp/physical_modelling/delay_line.h` | `626a4c24e72220ec…` |
| `plaits/dsp/physical_modelling/string.cc` | `290cf726aab4265e…` |
| `plaits/dsp/physical_modelling/string.h` | `807b982762f66195…` |
| `plaits/dsp/physical_modelling/string_voice.cc` | `5e18234d34e057b5…` |
| `plaits/dsp/physical_modelling/string_voice.h` | `9b1c64502b34ad76…` |
| `plaits/resources.h` | `a7ee997d0c951e96…` |
| `stmlib/dsp/dsp.h` | `98b42900c4accbe9…` |
| `stmlib/dsp/filter.h` | `f4bbf97ac8dfdea2…` |
| `stmlib/dsp/limiter.h` | `cd6f800fd570a16c…` |
| `stmlib/dsp/parameter_interpolator.h` | `4b05028c320e6946…` |
| `stmlib/dsp/units.cc` | `0acbe230ffaa2d18…` |
| `stmlib/dsp/units.h` | `70cf104c06f0e34a…` |
| `stmlib/utils/buffer_allocator.h` | `5f29d58fa9fd5cb0…` |

**NOT copied:** `plaits/resources.cc`. Upstream's is 76 KB of
wavetables and FM patches for engines we did not take; the string
path needs exactly one of its tables. Run
`scripts/gen-plaits-resources.sh` to emit that one.
