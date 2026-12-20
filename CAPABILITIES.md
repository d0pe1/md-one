# MD-One Bridge — capabilities for agents

**Audience:** agents driving Ableton Live through LOM-MCP.
**Scope:** the MD-One Bridge plugin and the MD-One FM-1 firmware. Nothing else in this repo.
**Last verified:** 2026-12-13.

Read §5 Hard rules before you do anything. One of them protects a second
physical instrument that this plugin must never touch.

Every claim below carries a status. Treat `INFERRED` as "probably true, nobody
has checked" and do not report it to a user as fact.

---

## 1. Identity

| | |
| --- | --- |
| Device | **FM-1_971** (M-VAVE FM-1, JieLi AC7911B8) |
| MIDI port | **`MD-One FM-1`** |
| Patch format | **723 bytes, magic `0xEE`** (`PATCH_MAGIC`, `firmware/firmware/src/drone.c`) |
| Device INFO | proto 1, magic `0xEE`, 3 voices × 64 params, 332 globals |
| Plugin | **MD-One Bridge**, VST3 + Standalone, audio-effect (`Fx|Analyzer`) |
| Install path | `C:\Program Files\Common Files\VST3\MD-One Bridge.vst3` |
| Host track | **`59-Audio`** — an **audio** track, device slot 0 |
| Plugin parameters | **521** = 520 device controls + `PROGRAM` at plugin index 0 |

**The plugin lives on an audio track and that is correct.** It is built
`IS_SYNTH FALSE` / `IS_MIDI_EFFECT FALSE` with `NEEDS_MIDI_INPUT TRUE`, so Live
will not host it on a MIDI track without an instrument in front of it. It
receives MIDI on an audio track perfectly well — see §3.

There is a second FM-1 on this machine. See §5.

### How the unit is identified — NOT by port name

**A port name is a claim, and the Bridge does not trust it.** This was settled
by an incident, not by argument: with only the R'LYEH unit plugged in, the old
rule "the only port containing FM-1" matched **it**, and the Bridge opened
another instrument's port once a second and fired MD-One's `HELLO` into it.
The name said `FM-1` and the name was true — it just never said *whose*.

Since that rewrite, every FM-1 port is a **candidate and nothing more**, and
identity comes from the `HELLO → INFO` handshake. Names keep exactly two jobs,
neither of them identity:

- **Pairing** — a host hands out input and output identifiers separately with
  no guaranteed order, so the two halves of one unit are matched by their
  shared product string (Windows appends a running index, which `baseName`
  strips). The USB serial would be a better key, but a MIDI port name does not
  carry it on any host this runs on.
- **Ordering** — knocking on the door marked `MD-One` first makes the common
  case one handshake instead of three. A hint about which door, never about
  who is behind it.

**The Bridge asks who, before what — since 2026-12-13.** `doHello` sends the
Felucca identity query (`00 59 11`) before anything else and accepts only a
unit reporting **`FM-1_971`**. Anything else — R'LYEH's `FM-1_7700`, stock
`FM-1_906`, a unit that answers nothing — is named, logged and let go of, and
the search carries on to the next candidate rather than stopping. **Nothing is
written to a unit that has not identified itself.**

The firmware answers that query from `ota_service()`, which runs in the **main
loop outside an update session** (`firmware/firmware/src/ota.c`), so a running
instrument identifies itself and not only one sitting in the update loader.

A valid INFO was never proof of *whose* instrument this is. `parseInfo`
validates protocol conformance and internal consistency — magic, proto, and
that voices × params + globals equals the reported byte count — and **both
units on this bench pass it**.

**Per-build, not per-unit.** `PRODUCT` is baked into the firmware image
(`firmware/tools/build.py:86`), so two MD-Ones flashed from one build report
the same string. That is enough to keep MD-One's patches away from another
project's instrument, and **not** enough to tell two MD-Ones apart. The
per-unit key is the flash part's factory UID. See §7.

### The flash UID, and the evidence it is real

Measured **2026-12-13** by reading Windows PnP device instance paths —
read-only, no device interaction:

```
MD-One FM-1   USB\VID_1209&PID_0001\46708C3C3333361500F1D95C
R'LYEH FM-1   USB\VID_1209&PID_0001\4670973C333336100073FB5C
```

> **The PID in those two lines is being retired.** As of 2026-12-13 MD-One
> builds `idProduct` **0x0971** (`FELUCCA_USB_PID` in `src/usb.c`), after its
> identity FM-1_971; R'LYEH is to take **0x7700**. The update loader keeps
> 0x0002 and 0x0001 — the pid.codes *test* id — is then used by neither. The
> paths above are the last reading under the shared PID, and are kept because
> the UID evidence below rests on them. See §7 for why a unique serial turned
> out not to be enough.

Two physical boxes, two distinct, non-degenerate values. Confirmed three ways:
this reading; an independent reading with both units attached at once; and the
project's working notes, which recorded the same second value on **2026-12-07** and read the shared `4670…333336…5C` as *two Puya parts off
one lot* — evidence the `0x4B` read is genuine rather than a stub.

The firmware already reads this UID at boot and sets the **USB serial** from it
(`hal/fm1_flash.h` `fl_uid_ram`, `src/platform.c:741` `usb_serial_set`),
precisely so two FM-1s can share a computer. It names the **box, not the
firmware**, and survives a reflash.

> **So the "both units share a USB serial" concern does not apply here.** It is
> real for firmware that sets no serial — such a device is identified by the
> port path it happens to be plugged into, and two of them are folded into one
> PnP container where the second never gets a MIDI endpoint. MD-One sets one,
> and so does R'LYEH.

**The plugin can now see it, as of the 2026-12-13 flash.** The UID is appended
to our own `BR_R_INFO` reply — not to the Felucca identity reply, which is the
vendor's format and the recovery path; see §7. A MIDI port name still does not
carry a USB serial on any host this runs on, so this reply is the only way the
plugin learns which box it is talking to.

Measured on FM-1_971 immediately after that flash:

| | |
| --- | --- |
| raw UID, 16 bytes from flash `0x4B` | `415035443333361500F1D95C0720B978` |
| folded to 12, as `usb.c` folds it | `46708C3C3333361500F1D95C` |
| what Windows shows for the device | `46708C3C3333361500F1D95C` |

The fold is the check, and it is one a person can redo by hand: the first four
bytes are XORed with the last four and the middle eight pass through —
`41^07=46`, `50^20=70`, `35^B9=8C`, `44^78=3C`. Three paths that do not share
code agree on the result: the firmware's own read of the part, the host fold in
`tools/fm1_bridge.py`, and the plugin's `usbSerialFromUid`.

**Observed, 2026-12-13:** ports enumerated as `MD-One FM-1`, `R'LYEH FM-1` and
`R'LYEH FM-1 #2`, distinct and correctly labelled. No swapped or stale name has
been observed on this machine — but absence of a sighting is not stability, and
nothing above depends on the names being stable.

---

## 2. Command surface

| Command | Transport | Channel | Values | Effect | Timing | Status |
| --- | --- | --- | --- | --- | --- | --- |
| Select slot | **Note On** | **16 only** | note `0..127` = slot; velocity ≥ 64 / < 64 | selects that bank slot and loads its patch | vel ≥ 64 = **now**; vel < 64 = **boundary** | **VERIFIED** 2026-12-13, in Live via LOM: note 3 vel 100 → slot 003; note 7 vel 40 → slot 007 |
| Select slot | Program Change | any | `0..127` | same as above | boundary (bank page policy) | **VERIFIED** 2026-12-10, on hardware, end to end |
| Commit policy | CC **102** | any | `0`=now `1`=beat `2`=bar `3`=2 bars `4`=4 bars; higher clamps | sets when later requests land | applies immediately | **VERIFIED** 2026-12-13, bench, remote port |
| Resend current slot | CC **103** | any | ≥ 64 | re-sends the current slot | current policy | **VERIFIED** 2026-12-13, bench, remote port |
| Next slot | CC **104** | any | ≥ 64 | slot + 1 | current policy | **VERIFIED** 2026-12-13, bench, remote port |
| Previous slot | CC **105** | any | ≥ 64 | slot − 1 | current policy | **VERIFIED** 2026-12-13, bench, remote port |
| Select slot | plugin param `PROGRAM` | — | `0..127` | selects that slot | boundary (bank page policy) | **VERIFIED** 2026-12-13, bench |
| Edit a device control | plugin param (520 of them) | — | per control | writes the control to the instrument | immediate | **VERIFIED**, pre-existing |
| Patch dump / load | SysEx on `MD-One FM-1` | — | 723 B, magic `0xEE` | plugin ↔ device only | — | **VERIFIED** |
| Note On on channels 1–15 | Note On | 1–15 | any | **nothing** — treated as somebody playing | — | **VERIFIED** 2026-12-13, bench |
| Note Off / velocity 0 | Note Off | 16 | — | **nothing** — not a request | — | **VERIFIED** 2026-12-13, bench |
| CC 102–105 over the **host** door | CC | any | as above | expected identical to the remote port | as above | **INFERRED** — both doors share `decodeRemote`, but only notes have been exercised through Live |
| Note timing, now vs boundary, **in Live** | Note On | 16 | velocity | — | — | **INFERRED** — the split is proven in the decoder and on the bench; in Live the bank marker follows the *request*, not the send, so it cannot distinguish them, and the transport was never started |
| Program change inside a **Live clip** | clip Bank/Sub-Bank/Pgm | — | — | — | — | **VERIFIED-NEGATIVE** — those fields live in the Notes box and are **not in the Live Object Model**. No agent can author one. Use a note. |
| `MD-One Bridge` as `output_routing_type` | — | — | — | — | — | **VERIFIED-NEGATIVE** — it never appears in `available_output_routing_types`. It is a **channel**. See §3. |
| Hosting the plugin on a MIDI track | — | — | — | — | — | **INFERRED** negative — it is an audio effect; Live requires an instrument before one on a MIDI track. Not tested. |
| Bank editing: Fill / Clear / Save / Load / Move | **UI only** | — | — | — | — | **VERIFIED-NEGATIVE by design.** Deliberately unreachable over MIDI: a stray CC mid-set would destroy a bank built before the set. Do not add it without asking. |

### Two doors, one meaning

The same messages arrive by two independent routes, and both call the single
decoder `fm1::decodeRemote`, so a message means the same thing either way:

- **Host door** — Live's own MIDI, routed to the plugin. This is the primary
  path and the one an LOM agent uses. See §3.
- **Remote door** — a loopback MIDI port whose name contains `MD-One Remote`,
  opened directly by the plugin. The host never sees it.

> **Reliability note on the remote door.** On 2026-12-13 six of its checks
> failed and then passed with no change to that code path. It is **timing
> dependent and intermittent, cause unknown**. Prefer the host door.

---

## 3. LOM recipe

### Send any command to the plugin

`MD-One Bridge` is **not** a routing *type*. It is a routing *channel*, and it
only exists once the type is set to the **host track**. An agent that looks
only at `available_output_routing_types` will conclude the plugin is
unreachable and be wrong.

1. Create a MIDI track: `live_set` → `create_midi_track` `[-1]`.
2. Set `output_routing_type` to the **host track**:
   `display_name = "59-Audio"` (category 4). Pass the object, not a string —
   `{"$path": "live_set tracks <n> available_output_routing_types <i>"}`.
3. Set `output_routing_channel` to **`16-MD-One Bridge`**. The channel list for
   that track is `1-MD-One Bridge` … `16-MD-One Bridge` (plus `1-kHs Limiter`).
   There is no `Track In`, because the host is an audio track.
4. Write notes into a clip on that track:
   `add_new_notes` with `{"$new": "Live.Clip.MidiNoteSpecification",
   "kwargs": {"pitch": <slot>, "start_time": 0, "duration": 0.5,
   "velocity": 100}}`.

**`pitch` is the slot. `velocity` is the timing.** ≥ 64 loads now, < 64 waits
for the commit boundary. The track's output channel is what makes it channel
16; the note's own channel is irrelevant and is rewritten by Live.

### Without starting the transport

Firing a Session clip starts Live's **global transport**, which starts every
externally synced box on this rig. See §5. To exercise the path without that:

1. Set the track's `input_routing_type` to an **existing** loopback port.
2. Set `current_monitoring_state` to `0` (In).
3. Play notes into that port from outside Live. They pass through live.

This is how §2's note rows were verified.

### Automatable plugin parameters

Live exposes only **configured** VST3 parameters to the LOM. On the current set
`lom_children` on the device returns **2**:

- `Device On`
- `V1 F1 CUT`

`PluginDevice.get_parameter_names(begin, end)` returns all **521**, but naming
one does not make it readable or writable through the LOM.

**`PROGRAM`** (plugin index 0, parameter id `program`) is the slot selector.
It is **not configured** by default, so it has **no automation lane and cannot
be read or set over the LOM** until somebody adds it by hand with Live's
Configure button. There is no LOM call that configures a parameter.

> **Do not use `V1 F1 CUT` to detect a slot change.** Selecting a slot calls
> `requestLiveLoad` and never touches published parameters. A null reading
> there means nothing.

To observe a slot change, read the BANK page's row marker in the plugin editor
(`is_editor_open` is writable over the LOM), or ask the user.

---

## 4. State & persistence

| What | Where | Notes |
| --- | --- | --- |
| **The bank** (128 slots) | inside the `.als` | plugin state, per project. Not a file. |
| Held project patch | inside the `.als` | 723 B image + its name, restored by `setStateInformation` |
| **Send on connect** | inside the `.als` | one bool, `sendOnConnect`. **Off** unless this set turns it on; absent in older sets, which read back off. |
| Pre-send device buffer | `C:\Users\<user>\Documents\MD-One\backups\connect-<stamp>-device.mdpatch` | written by send-on-connect *before* it replaces anything. A send is abandoned if this cannot be written. |
| Patch library | `C:\Users\<user>\Documents\MD-One\Patches\` | `.mdpatch` files, plus `.e8`/`.ea`/`.eb` migration siblings |
| Parameter descriptor cache | `C:\Users\<user>\Documents\MD-One\device-profile.mdprofile` | rewritten by the plugin on connect |
| The live patch | **on the device, in flash** | one patch. The device has no library. |
| Bridge log | **memory only** | not written to disk. Read it in the plugin's drawer. |

### Migrations

The format has moved `e7 → e8 → ea → eb → ec`. Each step has a migration script
under `tools/`, each with a self-test in the gate:

```
fm1_patch_e7_to_e8   fm1_patch_e8_to_ea   fm1_patch_ea_to_eb
fm1_patch_eb_to_ec   fm1_patch_ec_to_ed   fm1_patch_ed_to_ee
```

**The chain ends where `PATCH_MAGIC` says it does**, and `scripts/check-all.sh`
checks that this sentence is still true rather than asking you to believe it.
Earlier formats -- 691 B, 699 B, 709 B, 719 B <!-- doc-check: history --> are
what the converters above exist to carry forward.

691 B / `0xE7` <!-- doc-check: history --> **is** correct for the *stock*
M-VAVE firmware and appears legitimately in `docs/dsp/HOST_CONTROL.md`.

> This paragraph used to say "the chain ends at `ec` (719 bytes)" <!-- doc-check: history --> and warned
> that any document disagreeing was stale. The format moved twice; the warning
> did not. That is why the gate now derives these numbers from the code.

Migrations were run across the library on 2026-12-02. They could not reach
patch state embedded **inside** `.als` project files.

### Backups and restore

Patches are plain files; copy the `Patches` folder. A patch pulled off the
device round-trips byte for byte — the gate asserts 0 of 723 bytes differing.
**Flashing firmware is a separate, dangerous operation. See §5.**

---

## 5. Hard rules

1. **Never write to `FM-1_7700`.** There are two FM-1 units on this machine.
   `FM-1_971` on port `MD-One FM-1` belongs to this project. **`FM-1_7700` on
   port `R'LYEH FM-1` belongs to R'LYEH** and must never be written to. Before
   any write, pin the unit explicitly — the installer's `--info` must say
   `FM-1_971`. Never flash either unit without asking.
   **When flashing, pass `--expect FM-1_971`.** Since 2026-12-13 the installer
   **refuses** without it when more than one FM-1 is plugged in, before it
   reads the package and before it opens a port. It is still worth passing
   with a single unit attached: `--info` is something you read, `--expect` is
   something the machine enforces, and only one of those survives 2am.
   **Do not identify a unit by its port name.** See §1 — the Bridge does not,
   and neither should you.
   **Track `58-MIDI` in the current set has its output set to `R'LYEH FM-1/Ch. 1`.
   Do not send anything to that track.**
2. **Never overwrite the user's presets.** Write new files. The patch library is
   the only copy of sounds a person made.
3. **No virtual MIDI port create/destroy while Live is running.** Creating and
   destroying a port makes Live tear down and re-enumerate its WinMM/WDM MIDI
   subsystem; a failed close strands a handle and Live faults the next time it
   touches that subsystem. This is the best-supported explanation for two Live
   crashes on 2026-12-12/13. If you need a port, **create it once and hold it**.
   Use existing ports in preference.
4. **Do not fire Session clips without the user's explicit OK.** Firing a clip
   starts Live's global transport, which starts every externally clocked box on
   this rig. Use the no-transport recipe in §3 instead.
5. **Gateway tracks are untouchable.** Do not route to, retarget or modify them.
6. **Do not route notes to the `TR Command` track.** Another agent's note log
   depends on it staying clean.
7. **Do not add bank editing to the MIDI surface** (Fill, Clear all, Save, Load,
   Move). It is absent on purpose; see §2.
8. **Check the transport is stopped** before any structural call. Device and
   track changes block Live's main thread ~0.2–0.3 s each and can shift delay
   compensation, which desynchronises externally clocked gear.
9. **Remove temporary tracks and clips** you created, unless the user says to
   keep them.

---

## 6. Diagnostics

### `HOLD PROJECT` and the held banner

```
"Chordster 2" is HELD and has not been sent. 723 bytes.
```

**This is a mode working, not a fault.** `HOLD PROJECT` means the project keeps
its own patch and the instrument is left alone. The banner says so every time.
Do **not** report it as "Send is broken". Pressing **Send** pushes the held
patch; **Follow device** discards it and tracks the instrument instead.

### `SEND ON CONNECT` -- the one automatic write, and what gates it

Off unless a set turns it on (Device page, or the face reads `held -- sends on
connect`). When on, a **connect** -- the set opened and found the instrument, or
somebody plugged it in -- compares the instrument's buffer with the set's patch
and acts on the difference:

| Verdict | What happens |
| --- | --- |
| already matches, byte for byte | nothing is sent; the held banner is cleared, because it was saying something false |
| differs | the instrument's own buffer is written to `Documents\MD-One\backups\` **first**, then the set's patch is LOADed |
| the backup could not be written | **nothing is sent.** A send with no way back is not one this will make |
| sizes or magic disagree | nothing is sent; the set was saved under another firmware (§4 Migrations) |
| the set carries no patch | nothing is sent |

Every verdict is logged, including the four that write nothing -- the outcome
hardest to tell from a broken feature is the one where it correctly stays its
hand. The last one is also in the status strip's tooltip.

**It does not fire on a host state restore.** Live calls `setStateInformation`
during plug-in scans, A/B, preset switches and undo, and the bridge stays
connected through every one of them, so none of them produce the edge this
hangs off (`Fm1Bridge::onConnected`, fired once per handshake). The one race --
a handshake that lands *before* the host restores the set -- is closed by a
one-shot catch-up in `setStateInformation` that cannot re-arm itself.

**A LOAD is RAM only.** Nothing reaches flash, so the instrument's saved patch
is untouched whatever this decides.

The decision is `fm1::decideSendOnConnect` (`plugin/src/Fm1SendOnConnect.cpp`),
JUCE-free and pinned by the gate -- including the nine-byte drift
measured between two real dumps of FM-1_971 two hours apart on 2026-12-13.

### A refusal, when the instrument turns a patch away

`Fm1Bridge::doLoad` refuses a patch whose size or magic does not match the
firmware. Since 2026-12-13 the reason is appended to the held banner:

```
"X" is HELD and has not been sent. 691 bytes. <!-- doc-check: history -->
  The instrument refused it -- this patch is 691 bytes <!-- doc-check: history -->, the firmware wants 723 -- refused
```

Before that change the refusal existed only in the in-memory log, and the
symptom was a Send button that appeared to do nothing. If you see this banner,
the patch came from another firmware — see §4 Migrations. **Other refusal paths
still log only.**

### Connection state

The header reads `MD-ONE  ● LIVE` when the device is connected, and carries the
current patch name. The BANK page shows `<filled> / 128` and marks the
last-requested slot with a left-edge accent bar — that marker follows the
**request**, not the send.

### Logs

The Bridge log is **in memory only**; open the plugin's drawer to read it.
Nothing is written to disk. Live's own crash reports are minidumps under
`%APPDATA%\Ableton\Live Reports\Usage\*.crashlog`.

---

## 7. Open questions / backlog

| Item | State |
| --- | --- |
| **Fix 2 — migrate-on-load** | **BACKLOG, conditional.** When `setStateInformation` restores a patch from an older format, warn and offer a one-click migration. **Never silently rewrite** — a project file is the only copy of a sound somebody made. Ships **only if a real pre-Dec-2 set actually turns up**; no such set has been produced. |
| **The template bank is empty** | **Open.** The current default template carries `0 / 128`. Slot selection works and moves the marker, but there is nothing in the slots to load, so nothing reaches the instrument. Filling it is the user's call; it is saved in the `.als`, so it must be filled and then saved. |
| **Now-vs-boundary in Live** | **INFERRED.** Needs the transport running and a detector that distinguishes request from send. The bank marker cannot. |
| **CC 102–105 through the host door** | **INFERRED.** Shares a decoder with the proven path; never exercised through Live. |
| **Remote-port intermittency** | **Open.** Six checks failed then passed with no change to that path. Timing dependent, cause unknown. |
| **Other `doLoad` refusal paths** | **BACKLOG.** Only the held-banner path surfaces a reason; the rest still log only. |
| **SAFETY-1 — the Bridge pins the unit** | **VERIFIED on hardware 2026-12-13.** `doHello` reads the identity before anything is written and accepts only `FM-1_971`. Checked by running `mdone_device_probe` against FM-1_971 with R'LYEH's FM-1 attached on the same bench: it connects to `MD-One FM-1`, mirrors a 719-byte patch and walks 520 descriptors, and never writes to the other port. **The bench run earned its keep.** The first run REFUSED the correct instrument: `handleIncomingMidiMessage` dropped every SysEx not carrying `7D 4D 31`, and the identity reply is the vendor's `00 32 45` — so the answer was thrown away before anything could read it — while the parse demanded `F0 … F7` framing that `juce::MidiMessage` had already stripped. Two faults, both invisible to a test, because the parse was a `static` in a JUCE translation unit that nothing without a device could reach. The parse now lives in `Fm1Protocol` as `identityFromReply`, takes the bytes framed or not, and is pinned by the gate against the 39 bytes captured from the instrument itself. |
| **SAFETY-2 — `--expect` is compulsory with two units** | **VERIFIED on hardware 2026-12-13.** `fm1_install.py` refuses an install when more than one FM-1 is present and `--expect` was not given, before reading the package and before opening a port. Exercised for real: with both `MD-One FM-1` and `R'LYEH FM-1` enumerated, `--info --port "MD-One FM-1"` reported `FM-1_971  [running]`, and the install ran with `--expect FM-1_971` and finished `done: the FM-1 runs FM-1_971`. R'LYEH's unit was attached throughout and was never opened or written. Its unit counting strips the host's running index, and **must** require whitespace to do it: "FM-1" ends in a digit, so a careless pattern turns `MD-One FM-1` into `MD-One FM-`, counts one instrument as two, and refuses a legitimate install. That bug was written and caught by the new test. |
| **Picking between two MD-Ones** | **PARTLY IMPLEMENTED.** The decision layer exists and is tested (`fm1::pickUnit`, covered by the gate, no device): a saved unit that is absent is reported rather than silently replaced, two indistinguishable units are referred to a person, degenerate and duplicate UIDs are not treated as identities, and one unit with nothing saved binds exactly as before. **Not yet wired:** the search loop still binds to the first verified MD-One, the choice is not persisted in the `.als`, and there is no picker in the UI. Wiring it means handshaking every candidate on every scan rather than stopping at the first answer — more port traffic, on the behaviour implicated in this week's Live crashes — so it wants deliberate design. |
| **The unit reports its own UID** | **VERIFIED on hardware 2026-12-13.** The flash UID is appended to our own `BR_R_INFO`, which grew 12 → 28 bytes under its append-only convention; `BR_PROTO` did not move and a firmware without it still parses. **Deliberately NOT in the Felucca identity reply**, which is the vendor's format, is parsed by the vendor flasher and by the update loader — the recovery path — and is required to be exactly 34 decoded bytes by every parser here. Measured after the flash: raw UID `415035443333361500F1D95C0720B978`, folded to `46708C3C3333361500F1D95C`, which is byte-for-byte the USB serial Windows shows for the device. Three independent paths agree — the firmware's own read of the flash, the host fold in `tools/fm1_bridge.py`, and the plugin's `usbSerialFromUid` — and the plugin prints it. The serial is a FOLD, not the raw UID: 12 bytes, first four XORed with the last four (`usb.c` `usb_serial_set`). |
| **Two FM-1s on one VID:PID** | **FIXED AND VERIFIED ON HARDWARE 2026-12-13.** Ableton Live keys a MIDI port as `name{VID-PID-ordinal-direction-port}` — e.g. `MidiOut/External.Dev:MD-One FM-1{1209-0001-0-out-0}/0`, read out of a saved `.als`. **There is no serial in that key.** With both instruments on `1209:0001` — the pid.codes *test* id, inherited as a placeholder by both projects — the only discriminator was the ordinal, assigned by enumeration order, which moves whenever either unit is replugged or reflashed; Live then resolved a saved routing to whichever FM-1 held that slot regardless of the name in front of it. Observed: the morning's reflash left a set playing into nothing, and pruning Live's remembered devices did not fix it — nothing remembered was wrong. The per-unit USB serial was correct throughout and is simply not consulted. **MD-One now builds and runs `idProduct` 0x0971**; R'LYEH moved to 0x7700 the same day; the loader keeps 0x0002 through its own define, so the recovery path is untouched. Measured after the flash: `USB\VID_1209&PID_0971&MI_00` and `USB\VID_1209&PID_7700&MI_00`, two distinct devices. The identity, the flash UID and the USB serial `46708C3C3333361500F1D95C` all came through the PID change unchanged — independent evidence that the serial names the **box**, not the firmware. The PIDs are **not registered** with pid.codes; they are unique on this bench, which is the requirement. |
| **Live crash attribution** | **Best-supported, not proven.** Both faults were inside Live's own executable on the WinMM/WDM MIDI layer, with both plugins absent from the faulting stacks. Stack scanning was unsymbolised. See rule 3. |
