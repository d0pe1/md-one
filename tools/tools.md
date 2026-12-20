# tools/ — index

Every script or small program written for this repo lives under `tools/` and gets a row here. That covers one-time
probes too, so the next person can find what was measured and how. Columns: **Kind** = `reusable` (run it again)
or `one-time` (kept as a record of an investigation, may not build against today's tree).

## In-tree, reusable

These are run against a real instrument or in the gate, and are maintained.

| Tool | Kind | What it does |
|---|---|---|
| `fm1_bridge.py` | reusable | The reference host for the `BR_*` bridge protocol: `info`, `dump`, `load`, `verify`, `watch`, `bench`, `save`, `describe`, `get`, `set`. `bench --selftest` parses a synthetic telemetry frame with no device and is run by the gate. Defaults to `--port MD-One` so another FM-1 on the same bench cannot be written to by accident. Since 2026-12-13 `info` also prints the unit's flash UID and the USB serial it folds to, which is the only line that tells two FM-1s apart. |
| `dsp/host/headroom.cc` | reusable | **Where the output level actually sits**, and therefore whether OUT GAIN has anywhere to go. `make -C dsp headroom [N]`. Built for the TRS noise-floor question on 2026-12-17: R'LYEH had found ~12 dB unused into the DAC and added a stored GAIN trim, and the obvious move was to copy it. MD-One does not have that problem. Measured over 40 randomised drone and 40 struck patches: drones peak at **-2.4 dBFS** (-4.7 .. -1.2) with **12.2 dB** of crest, struck at **-3.1 dBFS** with **23.8 dB** -- and **nothing clips**, 0 of 80. There is only +1.3 / +2.1 dB of peak room, so a global boost is not available. The low number is the CREST, not the peak. Cross-checked against the four shipped presets rendered independently (-1.22, -4.15, -4.50, -1.28 dBFS), which is how the harness was trusted: it was wrong three times first -- a population of three voices at pick(80,127) that railed all eighty, a struck set built from Strike() alone that measured silence because Strike does not gate, and a reused block buffer that accumulated because `Drone::Render` ADDS into its output (`out[i] = sat(out[i] + s)`) and render_drone only escapes it by handing over fresh calloc'd slices. |
| `fm1_pc_test.py` | reusable | Places a program change a given number of milliseconds past a bar line and checks the pulse/remainder split. `--selftest` in the gate. |
| `live_midi_prefs_prune.py` | reusable | Removes stale MIDI device entries from Ableton Live's `Preferences.cfg`. Live remembers every MIDI port it has ever seen and **never forgets one**, so each reflash re-enumerates the FM-1 and adds another entry; the live device then shows as `MD-One FM-1 #2`, `#3`… while the set's routing still names the dead one, and the instrument goes silent. Run with Live closed. `--list` shows what would go, `--apply` writes, `--selftest` needs no file. 2026-12-13: pruned 8 stale entries per list (29 → 21) after the first flash left four `MD-One FM-1` entries plus `FM-1 Midi`, `Felucca`, `Felucca Update` and `MD-One FM-1 Update`. |
| `fm1_patch_*_to_*.py` | reusable | One patch-format migration each, walking a synthetic image of its own old format. Each has a `--selftest` in the gate — they are run **once**, by somebody who has just flashed a firmware that will not load their library, and there is no second attempt if one is wrong. The gate globs this pattern, so a new one is picked up without touching `check-all.sh`. **`ec_to_ed` is not like the others**: the four before it were appends, where nothing that already existed moved and the converter was three copies and a magic byte. <!-- doc-check: history --> That one grew `G_LFO_STRIDE` 9 → 10 for SYNC, so four bytes land *inside* `g[]` and all 189 globals above the LFO block slide up by four. It is the first that can get a patch wrong by being subtly misaligned rather than by failing outright — hence a selftest that walks every old byte to its new home by index, plus a negative control asserting that an append and an insertion of the same data differ at all. **`ed_to_ee` breaks the pattern the other way**: it is the first that changes *no* length and moves *no* byte. 723 in, 723 out, with two bytes meaning something new — SYNC became a switch and the subdivision moved onto the TIME knob. Every earlier bump could be spotted with a ruler; this one is invisible to a length check, so the magic byte is the entire defence, and the converter refuses `0xEC` and `0xEE` as firmly as it refuses a short file. Its sharpest test is a negative one: an FX channel's P2 is TIME on a delay and **RATE on a chorus**, so it reads the type byte first and a chorus must come through untouched. If that check ever fails the tool is destroying patches, not converting them. |
| `fm1_doc_check.py` | reusable | **Does the prose still describe the code?** Run by the gate's `docs` stage. It DERIVES the patch magic, the patch image size, the global count and the migration chain from the sources, then checks every tracked `.md` against them, and resolves every relative link. Written 2026-12-20, when the repository was already public and `CAPABILITIES.md` still advertised `719 bytes, magic 0xEC` -- two format bumps out of date -- while its own line 261 declared that any document saying so was the stale one. Four files quoted four different gate counts (10, 18, 19, 25) against an actual 33. First run: **62 drift sites**. It deliberately checks only facts with ONE machine-readable source and refuses to grade prose about DSP behaviour, because a checker that cries wolf gets switched off -- the same reason it exempts `the first 109 globals` and `189 globals above the LFO block`, which are true statements about a subset. A `<!-- doc-check: history -->` marker exempts a line, and is named `history` rather than `ignore` so the exemption is a claim a reader can check. It also checks that a control which EXISTS is documented at the slot it exists at -- the error that prompted the tool and then survived it: `DELAY.md` placed SYNC at slot 12 for as long as SYNC has existed at slot 5, and HICUT at 3 where the build has DAMP. Its first version reported all eight of REVERB.md's controls as misplaced, which was the tool being wrong: that table is headed `| # |` and numbers rows from one. It now fires only where the column is actually called `slot`. Its own matchers have a `--selftest` in the gate: the bug that shipped first was `"0xEE".upper()` returning `0XEE`, so nothing ever matched the CURRENT magic. |
| `dsp/host/sync_probe.cc` | reusable | **Does tempo sync actually land on the beat, and does turning it on click?** `make -C dsp sync`. Thirteen checks over the delay and the LFOs. Its value is mostly in what it caught about itself: an impulse train measured *silence* because a moved tap reads the gap between echoes (now a level guard); the discontinuity fell *between* buffers because the change happened between two `run()` calls (now inside the loop via `chg_at`); 220 Hz fits 11025 samples exactly 55 times, so the tap landed on an identical phase and the click had been tuned away by accident (caught by a negative control); and the test jump crossed a rate-stage boundary, where `d_q8 >> sh` leaves the tap on the same line position and there is no step at all — which is also the finding that retired one of the two blockers originally named for tempo-synced delay. Final numbers: **10016 bare, 268 faded, 306 steady**. LFO side: periods come to `ceil()` of the exact subdivision at every division, and halving the tempo doubles the period to four decimals. |

The installer lives in `firmware/tools/fm1_install.py`, not here; see the note at the end of this file.

## from-c-temp-2026-10/: rescued from `C:\temp` on 2026-12-13

Written Oct 2026 during the FM-1 DSP and protocol work, left in `C:\temp`, then moved here. All are **one-time**:
paths and headers point at the October tree (e.g. `vscratch/*.cc` include `../../temp/GitHub/fm1-laboratory/...`),
so expect to fix includes before rebuilding. Build output and binaries were deleted, not kept. Device dumps and
measurement scripts from the same period are in `archive/c-temp-2026-10/` (git-ignored).

| Tool | Kind | What it did |
|---|---|---|
| `fm1_probe.py` | one-time | Bench harness: drives MIDI at the FM-1 and reads its own counters around it. Imported by the other `fm1_*.py`. |
| `fm1_attack.py` | one-time | Samples block load through a long ATTACK, to price the envelope stage live. |
| `fm1_decay.py` | one-time | Strikes three notes, then watches block load settle. |
| `fm1_sustain.py` | one-time | Holds voices sounding with zero MIDI traffic and reads the load. |
| `fm1_envstage.py` | one-time | Prices the VCA envelope stage, with no MIDI inside either measurement window. |
| `fm1_bisect.py`, `fm1_bisect2.py` | one-time | Bisects the ~4-point post-note load transient: voice vs. rack, then by voice and knob. |
| `fm1_cc.py` | one-time | Rebuilds the voice CC map from `fm1_params.h` (same rule as `fm1_ccmap_build`). |
| `blocksweep.sh`, `blocksweep2.sh` | one-time | Cycles per block as a function of where in the run the block sits. |
| ~~`inst_dbg.py`~~ | — | **Moved to `archive/c-temp-2026-10/`. It is not a debug script — see the note below.** |
| `fm1_base_check/`, `fm1_wt_check/`, `fm1check/` | one-time | Snapshots of the host-side protocol selftest (no device) against the base and wavetable builds, plus a patched variant. Superseded by the in-tree selftest. |
| `fm1-loop-test/loop_sim_test.cpp` | one-time | Reproduces, without Ableton, the two Bridge bugs that Ableton found. |
| `fm1geom/geom.cpp` | one-time | Geometry probe linking `mdone_protocol`, reporting the patch layout. |
| `librarian_proof/` | one-time | Proof harness: drives `fm1::Librarian` against a temp folder (tagging, round-trips). |
| `tabproof/` | one-time | Reuses the selftest's synthetic descriptor stream to prove the tab layout. |
| `scratch_fm1/damp_knob.cc`, `damp_probe.cc`, `dly_probe.cc` | one-time | Delay DSP: the damping one-pole's real corner, plus feedback-path response and TIME glide. |
| `vscratch/*.cc` | one-time | Drone engine probes (`fm1_drone.h`): reverb cost (`cyc`, `hall`), oscillators (`saw`, `saw2`, `freq`, `noise`), model, scan, settle. |
| `slewprobe/hw.cc` | one-time | Toolchain smoke test (22 bytes). |

### `inst_dbg.py` — why it is in `archive/` and not here

The name reads as "instrument debug". It is not. It is **`inst`all `d`e`b`u`g`: a
copy of the FM-1 firmware installer**, with the same docstring, the same
`--info` / `--expect` / `--force` arguments and the same OTA write loop as
`firmware/tools/fm1_install.py`. It writes firmware.

It was moved out for two reasons, and the licence is not one of them:

- **It is a stale duplicate of a live tool** — 541 lines against the in-tree
  installer's 560. Two installers in one repo, one of them nineteen lines
  behind, sitting on the only path that can brick a unit, is a footgun. The
  original is `firmware/tools/fm1_install.py`; use that one.
- **The "third-party, keep it on the GPL side" warning was a false alarm.**
  `firmware/tools/fm1_install.py` carries the *identical* copyright line —
  GPL-3.0-only, © Leo Kuroshita (@kurogedelic), Hügelton Instruments. This
  author's work is already first-class in this repo, inherited through Dinghy
  and Felucca (`docs/LICENSE_REGISTER.md`). The repo is **GPL-3.0-only
  throughout**, so a GPL-3.0 tool under `tools/` was never a boundary problem.
  The boundary that does exist is `dsp/`, which stays MIT and GPL-free; no
  Python tool goes near it.

If you want the October copy for archaeology it is in
`archive/c-temp-2026-10/inst_dbg.py` (git-ignored). **Do not run it.**
