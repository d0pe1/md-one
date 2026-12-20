# Installing MD-One on an FM-1

MD-One **replaces** the firmware on an M-VAVE FM-1. It is not a patch, a mode
or an add-on: the pocket FM synthesiser you bought becomes a three-voice drone
machine, and M-VAVE's own instrument is no longer on the device.

Read the next section before anything else. It is short, and it is the part
that is genuinely irreversible-ish.

---

## Read this first: you cannot back your device up

**There is no way to dump firmware off a connected FM-1.** The flash is a Puya
P25Q80H die co-packaged inside the AC7911B SoC, so there is no external chip to
clip onto, and no documented read path over USB. Tools that advertise "FM-1
firmware extraction" carve the image out of M-VAVE's *updater*, not out of your
unit.

So the usual advice — take a backup, then flash — is not available here. What
is available instead:

| | |
|---|---|
| **A stock image to roll back *to*** | M-VAVE ship one inside their M-UPGRADE updater. **This repository cannot give it to you** — it is their binary, not ours, and `artifacts/` is deliberately gitignored for that reason. Get it from M-VAVE before you start if you want a return path. |
| **The device can recover itself** | Two failed boots drop it into USB rescue automatically; `OCT−` at power-on does the same deliberately. A build that boots but misbehaves is provably recoverable — that loop has been walked end to end on hardware. |
| **A last resort below all that** | the chip mask ROM, which M-VAVE's web installer can always reach. Verified by others, **not** by this project, and it needs an RP2040 dongle. |

Details and the evidence for each: [FIRMWARE_SAFETY.md](FIRMWARE_SAFETY.md).

**If a working stock FM-1 matters to you more than trying this, stop here.**
That is a reasonable decision and this document would rather you made it now
than halfway through.

---

## What you need

- an **M-VAVE FM-1** and a USB cable that carries data
- **Python 3**, with `mido` and `python-rtmidi`:
  ```sh
  pip install mido python-rtmidi
  ```
- a firmware package — `firmware/build/dinghy.fwsc`. Either build it (see
  [BUILD_AND_TEST.md](BUILD_AND_TEST.md)) or take one from the repository's
  releases.
- **your DAW closed.** Anything holding the FM-1's MIDI port exclusively will
  make the install fail with `disconnected after 0 requests; nothing was
  written`. Flashing also re-enumerates the device over USB, which some hosts
  do not survive gracefully.

## Install

Check what the installer can see:

```sh
python firmware/tools/fm1_install.py --info
```

It prints one line per FM-1 — its firmware identity, whether it is running or
already in update mode, and the MIDI port it answered on. A factory unit
reports a stock identity such as `FM-1_015` or `FM-1_906`; a unit already
running MD-One reports `FM-1_971`.

Then write it:

```sh
python firmware/tools/fm1_install.py firmware/build/dinghy.fwsc
```

The device restarts on its own and the installer re-reads its identity to
confirm the write landed. Expect `done: the FM-1 runs FM-1_971`.

### If you have more than one FM-1 attached

`--expect` becomes **mandatory** and the install is refused without it:

```sh
python firmware/tools/fm1_install.py firmware/build/dinghy.fwsc \
       --port "MD-One" --expect FM-1_971
```

The reason is worth understanding rather than working around. The model check
that guards an install compares `FM-1` against `FM-1` — it has to, because
writing MD-One onto a device still running stock M-VAVE firmware *is* the
ordinary first install. That check therefore cannot tell two FM-1s apart, and
without `--expect` the package goes to **whichever unit answers the handshake
first**. `--info` prints the identity to pin.

## Afterwards

**Your existing patches will not load.** MD-One stores a 723-byte patch image
with a magic byte that changes whenever the format does, and the firmware
refuses an image from a different era rather than reading it wrong. If you are
coming from an earlier MD-One build, run the converters in `tools/` in
sequence — each one is `fm1_patch_<from>_to_<to>.py`:

```sh
python tools/fm1_patch_ed_to_ee.py --in-place ~/Documents/MD-One/Patches
```

Each keeps your original alongside the converted file. They are run **once**,
by somebody who has just flashed a firmware that will not load their library,
so each has a self-test in the gate.

## When it goes wrong

Most install failures are not the device. The three that cost the most time:

- **Do not pipe the installer's output.** A pipeline buffers it, so an
  installer that is working and one that is wedged look *identical* — no output
  at all. Use `python -u` and let it stream.
- **Do not kill a transfer.** Killing one mid-frame leaves the loader and the
  installer out of step and the next attempt blocks. Power-cycle instead.
  A killed transfer is still safe: the OTA commits only at the very end, so the
  device boots back into the build it already had.
- **A dark screen during the update is correct.** The update loader has no LCD
  driver. `Felucca Update` enumerating with a black screen is it working.

If the MIDI port vanishes entirely, in both the app and rescue mode, the
problem is usually the host rather than the firmware — see "When a flash goes
wrong, read this before theorising" in
[FIRMWARE_SAFETY.md](FIRMWARE_SAFETY.md).

## Playing it

The instrument reaches a DAW as **USB audio** — it presents a capture endpoint,
no analogue round trip. Note that the analogue jack and the USB stream are
separate paths: hearing sound through a mixer proves nothing about the USB
side, which cost days once.

For driving it from a host or an agent — the full command surface, the Ableton
routing recipe, and what is saved where — start at
[../CAPABILITIES.md](../CAPABILITIES.md).
