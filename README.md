# MD-One

A **Mutable-derived drone machine** for the **M-VAVE FM-1** — a pocket
six-operator FM synthesizer built on a JieLi AC791N with the proprietary pi32v2
CPU. MD-One replaces its firmware with four Braids oscillators, tuned combs and
a modulation system, delivering into a DAW over USB audio.

*MD = Mutable Droner. The working directory is still `fm1-laboratory/`; the
instrument is MD-One.*

**It runs on hardware.** First flashed 2026-10-22 to the development unit; the
second unit stays boxed as a known-good reference. It boots, sounds, reports
**42% CPU (peak 45%)** on its own HOME page, and the rescue path has been
walked end to end on the device — see [docs/FIRMWARE_SAFETY.md](docs/FIRMWARE_SAFETY.md).

That line above about delivering into a DAW is the premise of the whole
instrument, and it was asserted for most of this project's life without ever
being tested. It is now measured: the FM-1 presents a **capture** endpoint,
and 2 s recorded from it reads **−3.2 dBFS peak, 99.6% non-zero, genuinely
stereo**, identically across MME, WASAPI and WDM-KS. The engine reaches a DAW
as digital audio with no analogue round trip.

Two things that cost real time and are worth knowing up front. The audio you
hear through a mixer may be the **analogue jack**, which proves nothing about
the USB path — they are separate, and ours was silent over USB for days while
sounding perfectly through the jack. And the capture stream can enter a state
where it streams digital zero until the device restarts; see
[docs/BUILD_AND_TEST.md](docs/BUILD_AND_TEST.md).

Host-side numbers in `docs/` come from the [fm1-emu](https://github.com/joakimeriksson/fm1-emu)
emulator, which is trustworthy for logic and **1.92× optimistic on timing** —
every timing claim is now checked against the device.

Licensing is **GPL-3.0-only**, inherited from Dinghy, with `dsp/` deliberately
MIT and free of GPL code so the engine stays reusable — see
[LICENSING.md](LICENSING.md).

**Putting it on your own FM-1:** [docs/INSTALL.md](docs/INSTALL.md). Read its
first section before you start — you **cannot** take a backup off an FM-1, and
that changes what "try it and see" costs.

**Driving the instrument from an agent or a DAW:** start at
[CAPABILITIES.md](CAPABILITIES.md). It is the contract for anything automating
the MD-One Bridge — the full command surface with a proven/inferred status on
every row, the exact Ableton routing recipe, and what is saved where.

## Status

**It runs on hardware, and this is what that currently means.**

| Layer | State |
| --- | --- |
| pi32v2 toolchain | **verified** — compiles and disassembles |
| Firmware build | **verified** — reproduces Dinghy 0.3 *byte for byte* |
| Emulator | **verified** — runs stock and our own builds, with audio and screen |
| Host DSP harness | **verified** — the gate is green, target rule check clean |
| Braids port | **verified** — all 48 shapes build for pi32v2, in tune at 44.1 kHz |
| Drone engine | **working** — 3 voices, two filters, a 4-channel FX rack, EQ, patchbay |
| Modulation | **working** — 4 LFOs, 4 envelopes, a 32-slot matrix, tempo sync |
| Our firmware | **running on the device** — 9 menus, every parameter reachable |
| Physical hardware | **flashed and playing** — 42% CPU, peak 45%, measured on the unit |

What it costs, measured rather than estimated:
[docs/MEASUREMENTS.md](docs/MEASUREMENTS.md).

## The three layers

Each is independently testable and catches a different class of bug. The
device is the fourth layer, and it confirms rather than discovers — every
timing claim in `docs/` is checked against it, because the emulator is
**1.92x optimistic** on timing.

```
dsp/            the mathematics            < 1 s     no device, no firmware
dinghy host     the firmware's C natively  ~2 s      real app code, WAV + screens
fm1-emu         the whole device           ~4 s      CPU, audio ISR, SPI display
```

## Quick start

```powershell
# references + toolchain (once)
.\scripts\clone-references.ps1
.\scripts\fix-line-endings.ps1 -Force
wsl -d archlinux -- bash scripts/setup-wsl-toolchain.sh
wsl -d archlinux -- bash scripts/verify-toolchain.sh

# emulator
cd references\fm1-emu; cargo build --release -p fm1-emu -p fm1-live; cd ..\..

# build everything and RUN it -- the gate before any commit
wsl -d archlinux -- bash scripts/check-all.sh
```

`check-all.sh` builds the DSP tests, the chip-rule check, the host renderers,
the three target probes and the firmware, then **loads the firmware into the
emulator and asserts it boots and makes a sound**. Compiling is not verifying:
three consumers of the parameter table sat broken for days because nothing
built them together.

Exact commands and their real output: **`docs/BUILD_AND_TEST.md`**.

## Layout

**Start with [`docs/ROADMAP.md`](docs/ROADMAP.md)** for what the instrument is
and where it stands, and [`docs/UX_DESIGN.md`](docs/UX_DESIGN.md) for the
control surface. [`docs/BRAIDS_SHAPES.md`](docs/BRAIDS_SHAPES.md) is the
player's reference: what TIMBRE and COLOR do on each of the 48 oscillators,
derived from the vendored renderers. For the wire -- the SysEx a host speaks
to the device, and the program-change path a DAW drives it through -- see
[`docs/BRIDGE_PROTOCOL.md`](docs/BRIDGE_PROTOCOL.md).

```
docs/          roadmap, UX design, environment, repo map, hardware,
               build+test, safety, licences, platform survey, Braids port,
               shape reference, MIDI spec, bridge protocol, drone engine,
               open questions,
               SIGNAL_FLOW.html -- the diagrams, open in a browser
references/    upstream clones, read-only, pinned (gitignored)
firmware/      our firmware -- empty, deliberately
dsp/           shared/ (integer, ships) + host/ (float reference) + target/ + tests/
scripts/       setup, verification, fetch, run, analysis
artifacts/     builds, downloads, rendered audio, screenshots (gitignored)
tools/         empty -- toolchains live outside the tree, see tools/README.md
```

## The documentation

Roughly 1.2 MB of it, and the DSP write-ups are the bulk. They are design
documents rather than API references: each effect records what was built, what
was measured, and what was rejected.

| If you want to | Read |
|---|---|
| put this on your FM-1 | [docs/INSTALL.md](docs/INSTALL.md) |
| understand what can go wrong first | [docs/FIRMWARE_SAFETY.md](docs/FIRMWARE_SAFETY.md) |
| drive it from a DAW or an agent | [CAPABILITIES.md](CAPABILITIES.md) |
| know how the instrument is built | [docs/DRONE_ENGINE.md](docs/DRONE_ENGINE.md) |
| read the DSP in depth | [docs/dsp/](docs/dsp/) — reverb, delay, chorus, comb, filter, EQ, saturation, bitcrush, granular, width |
| see what any of it costs | [docs/MEASUREMENTS.md](docs/MEASUREMENTS.md) |
| build and test it | [docs/BUILD_AND_TEST.md](docs/BUILD_AND_TEST.md) |
| avoid the traps this codebase sets | [docs/BUG_FAMILIES.md](docs/BUG_FAMILIES.md) |

**The documentation is checked by the build.** `scripts/check-all.sh` has a
`docs` stage: `tools/fm1_doc_check.py` derives the patch magic, the patch image
size, the global count and the migration chain from the sources and fails the
gate if the prose disagrees. It was written after this README's own status
table had been wrong in public for weeks.

## How the platform was verified, rather than assumed

**The toolchain is real.** JieLi's clang 4.0.1 with the `pi32v2` backend
compiles C to `ELF32-pi32v2` (`e_machine 0xf1`) and the vendor objdump
disassembles it. The ISA is Blackfin-style algebraic assembly with
scaled-index addressing and multi-register push/pop.

**The build pipeline is exact.** Our Dinghy 0.3 build matches the author's
published release byte for byte:

```
4e907044a7bda340317fc910d33a0e006eb4d587e08d8980de74d7edcca3ca8e
```

Compiler, SDK revision, flags and packaging all match. This is the strongest
validation available without hardware.

**The emulator closes the loop.** Holding note keys 7 and 11 produced 261.5 Hz
and 329.1 Hz — C4 and E4, a major third, matching the 4-semitone spacing — and
the rendered panel agrees:

![Dinghy running in the emulator](docs/media/emu-dinghy-screen.png)

Our *own* build runs there too, so edit → build → emulate → listen works today.

**The DSP harness respects the real chip.** No float, no 64-bit division,
enforced by compiling `dsp/shared/` with the actual target compiler. Tuning
holds to 0.0009 cents; fixed point tracks a double reference at 84.5 dB.

## Why Dinghy

Dinghy came into this project as an outside suggestion, so it was surveyed
against nine other firmwares (`docs/PLATFORM_SURVEY.md`):

* **No shipped firmware uses Dinghy as a base** — of 49 catalogued firmwares,
  20 declare a lineage: Felucca 10, SLOOP 7, X0X 2, Dinghy **0**.
* But there is only **one** FM-1 platform. 9 of 10 repos share the identical
  layout, and all 17 of Dinghy's HAL files exist in every one of them.
* **Dinghy's HAL matches the ecosystem majority on all 17 files** — it is a
  minimal cut of the common platform, not a stale fork.
* Its `platform.c` *is* unique and three weeks old, which is the real risk.
  Mitigated: our build reproduces the release byte-for-byte, and obervave and
  zp12 (same author, shipped) are the fallback.
* Dinghy has **no MIDI CC parsing**, so the parameter layer will be modelled
  on obervave's `pdef_t` table instead of invented.

## Licensing

**GPL-3.0-only**, inherited from Dinghy — everyone handed a build is entitled
to the complete source. `dsp/` is deliberately **MIT and free of GPL code**, so
the synthesis engine stays reusable outside this device. Neither M-VAVE's stock
firmware nor the JieLi toolchain is redistributed here.

Details, and the per-file register: [LICENSING.md](LICENSING.md),
[docs/LICENSE_REGISTER.md](docs/LICENSE_REGISTER.md).

## Open questions

Ten, in `docs/OPEN_QUESTIONS.md`. The two that could cost real time:

* **Q1** — the toolchain download is unpinned; archive `~/.jieli/` before
  depending on a build.
* **Q2** — we have no cycle-accurate target cost model, only host-relative
  timing. `fm1-emu`'s `--trace` and PC histogram may give one without hardware.
