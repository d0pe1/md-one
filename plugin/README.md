<!-- SPDX-License-Identifier: GPL-3.0-only -->

# MD-One Bridge

A VST3 and a standalone that talk to an M-VAVE FM-1 running this repository's
firmware, over the USB MIDI SysEx bridge in `firmware/firmware/src/bridge.c`.

It does four things:

* **keeps the patch with the project** — the 687-byte image goes into the DAW's
  session file and comes back out of it,
* **a librarian** — name, store, browse and recall patches on disk, beyond the
  one the instrument's flash holds,
* **a live telemetry view** — load, peak, late blocks, MIDI gaps over a
  millisecond and the breadcrumbs that say what the main loop was doing,
* **keeps up with the panel** — `45 CHANGE` deltas are applied to a mirror of
  the patch as you turn things on the instrument.

**Parameter automation is deliberately not in this version.** See
[The seam](#the-seam-parameters-enumerated-from-the-device).

## Audio is not this plugin's job

The FM-1 is class-compliant USB audio. Its output arrives in the DAW as an
ordinary input and you route it like any other. `processBlock` passes its
buffer through untouched. A VST3 cannot capture from an arbitrary USB device
and this one does not try — put the plugin on the track that is already
carrying the FM-1's input and it has something to sit on.

## Building

CMake, MSVC, and JUCE pulled in at configure time. JUCE is **never vendored
into this repository**; `.gitignore` keeps `plugin/build/` out of git.

On the machine this was written on, `cmake` is not on PATH:

```
set CM="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

%CM% -S plugin -B plugin/build -G "Visual Studio 17 2022" -A x64
%CM% --build plugin/build --config Release
```

JUCE 8.0.15 is cloned by `FetchContent` on the first configure; it is a large
download. To reuse a checkout you already have:

```
%CM% -S plugin -B plugin/build -G "Visual Studio 17 2022" -A x64 -DFM1_JUCE_PATH=C:/path/to/JUCE
```

What comes out:

```
plugin/build/MDOneBridge_artefacts/Release/VST3/MD-One Bridge.vst3
plugin/build/MDOneBridge_artefacts/Release/Standalone/MD-One Bridge.exe
```

Copy the `.vst3` folder to `C:\Program Files\Common Files\VST3\` for a DAW to
find it, or point the DAW's scanner at the build tree.

## Checking it

Three programs, and they check three different things. "It configured" is not
"it built", "it built" is not "a host loaded it", and none of those is "it
talked to the instrument".

```
plugin\build\Release\mdone_protocol_selftest.exe
```

The wire format with no device and no JUCE: pack7/unpack7, the CRC, the frame,
the patch layout derived from INFO, the change parser, and a rev-6 telemetry
frame built the way `br_telemetry` builds it and pushed through the real
packing. The numbers are the same invented numbers `fm1_bridge.py bench
--selftest` uses, so the two decoders are checked against each other.

```
plugin\build\mdone_device_probe_artefacts\Release\mdone_device_probe.exe 10
```

The transport against the real instrument with no plugin around it. **Reads
only** — HELLO, DUMP, SUBSCRIBE, TELEMETRY. Prints the ports it found, the
handshake, the patch it mirrored, every change the device pushed and one
telemetry frame.

```
plugin\build\mdone_vst3_load_test_artefacts\Release\mdone_vst3_load_test.exe "plugin\build\MDOneBridge_artefacts\Release\VST3\MD-One Bridge.vst3"
```

A host, loading the built `.vst3`: scans the bundle, instantiates through the
VST3 factory, runs 32 blocks of audio through it, opens the editor, and checks
that a real 687-byte patch with the firmware's magic comes back out of
`getStateInformation`.

## What it will not do

**It never writes flash on its own.** `settings_save` erases a 4 KiB sector
with the interrupts masked and the audio stops for about 17.4 ms. The only
thing in this plugin that reaches it is the **SAVE to flash** button, behind a
confirmation, and it is the same thing SHIFT+SAVE does on the panel. Nothing
saves on edit, on close, on a timer, or on a project save.

**A patch LOAD is also a button, never automatic.** A LOAD does *not* write
flash — `br_load_end` calls `patch_apply` and nothing else — but it does
rewrite every parameter on an instrument you may be playing.

**It does not flood the port.** The protocol's per-chunk ack is the
back-pressure: the next LOAD chunk does not leave until the device has acked
the last one. Telemetry polling is floored at 250 ms, because a telemetry round
trip runs between two `midi_service` calls and widens the very MIDI gap being
measured — the frame reports its own cost as `this command`.

## Opening a project with no device connected

**The patch is restored into the plugin and is not sent to the instrument.**
`setStateInformation` puts the 687 bytes in the project slot, turns *Follow the
device* off, and raises a banner saying the patch is held. Sending it is one
button on the Device page.

There is no timer, no send-on-connect, and no preference that turns one on.
Three reasons:

* a LOAD overwrites every parameter on an instrument someone may be playing,
  and doing that because a window opened is not something anybody asked for;
* the device may be holding the newer sound, and whoever opened the project
  cannot know which of the two is wanted;
* hosts restore state at moments the user is not thinking about the instrument
  at all — plugin scans, A/B, preset switches, undo.

While *Follow the device* is on and a device is connected, the project's copy
tracks the instrument, so saving the project saves what you were hearing.
Recalling from the librarian turns it off, because a recalled patch is not what
the instrument is playing and following would throw it straight back away.

## The seam: parameters enumerated from the device

`src/Fm1ParameterDirectory.h` is the only thing in this plugin that knows what
a parameter is. It can be built two ways:

* `buildFromInfo()` — the **geometric fallback**, which exists today. The INFO
  reply gives the voice count, the per-voice parameter count, the global count
  and `sizeof(patch_t)`; `patch_t`'s shape is fixed by the firmware. That is
  enough to say *where* every parameter lives and nothing at all about *what*
  it is, so names come out as `V1 P07` / `G145`. `isAuthoritative()` is
  **false** and every address is the null address.

* `buildFromDescriptors()` — the **device-told** form, which is what automation
  has to be built on. The firmware side **landed on 2026-10-28, while this
  plugin was being written**: `BR_C_DESCRIBE` (`0x0A`) walks the whole
  instrument, one block, or one instance, and answers in `BR_R_DESC` (`0x47`)
  frames of `BR_D_BLOCK` / `BR_D_CTRL` records — `(block, instance, control)`,
  max, default, kind, flags and a name — with records allowed to straddle a
  frame and a CRC over the concatenated stream. `INFO` now appends a feature
  byte and a block count, and **this host already reads them**:
  `DeviceInfo::speaksParameterAddress()` is true against the firmware on the
  bench, and `mdone_device_probe` prints it.

  The **parser is deliberately not written yet**. That work is in flight in the
  same file it is defined in; a parser written against a format still being
  edited is a parser that compiles and is wrong, and addressing the wrong
  parameter is the one failure this whole protocol is built to avoid. The
  records also carry `BR_CF_DYNAMIC` — an FX slot's name depends on the
  channel's loaded TYPE and has to be re-read when a `CHANGE` moves it — which
  is a cache-invalidation rule rather than a one-shot parse. It returns `false`
  and the caller falls back.

Nothing here hardcodes 494 parameters. The number is computed as
`voices * params + globals` from the INFO reply and appears nowhere as a
literal. **No automation parameter is published to the host** — the VST3 shows
only the bypass JUCE's wrapper adds — and none should be until
`isAuthoritative()` is true, because a host that learns 494 lanes keyed to
positions in a struct breaks the moment the struct grows.

`struct Address { block, instance, control }` is already defined and already
carried on every entry, unused, so the shape the descriptor dump has to fill is
written down.

### The one thing the firmware still does not say

A `BR_D_CTRL` record gives the triple, the range and the name, but **not the
byte offset into `patch_t`**. This plugin's whole model is the 687-byte image —
a dump is an image, a LOAD is an image, and a `45 CHANGE` is a run of bytes in
that image — so without an offset a descriptor cannot be joined to the byte a
change arrived on, and the directory would have two halves that cannot be
matched up.

Either an offset in the record, or a documented triple → offset rule the host
can apply, closes that. (`dsp/engine/fm1_blocks.h` resolves a triple to a flat
index and is MIT, so a host could in principle do the arithmetic — but
duplicating the firmware's tiling in a second place is exactly the mirrored
constant this protocol was designed not to need.)

## Licence

**GPL-3.0-only.** JUCE under its free terms is GPL-3.0, so everything under
`plugin/` is GPL-3.0 — the same licence as `firmware/`.

`dsp/` is MIT and **stays MIT**. This directory depends on nothing in `dsp/`
and contributes nothing to it; the protocol constants here are mirrored from
`firmware/` (GPL-3.0) and from `tools/fm1_bridge.py` (GPL-3.0). A GPL work may
use MIT headers, but nothing GPL may flow the other way, and nothing here does.

JUCE is **not vendored**. It is fetched into `plugin/build/`, which
`.gitignore` excludes, or pointed at an existing checkout outside the tree.

## Layout

```
plugin/
  CMakeLists.txt
  src/
    Fm1Protocol.{h,cpp}            the wire format. No JUCE in it.
    Fm1Telemetry.{h,cpp}           the rev-6 frame, offsets mirrored from fm1_bridge.py.
    Fm1ParameterDirectory.{h,cpp}  THE SEAM.
    Fm1Bridge.{h,cpp}              MIDI ports, the thread, the state machine.
    Fm1Librarian.{h,cpp}           .mdpatch files on disk.
    PluginProcessor.{h,cpp}        project state, and the decision about restoring it.
    PluginEditor.{h,cpp}           Device / Librarian / Telemetry.
  tests/
    protocol_selftest.cpp          no device, no JUCE.
    device_probe.cpp               the transport against the real instrument.
    vst3_load_test.cpp             a host, loading the built .vst3.
```

`.mdpatch` files are the 687 raw bytes and nothing else — byte-for-byte what
`fm1_bridge.py dump` writes and what `fm1_bridge.py load` takes, so the two
tools hand files to each other.
