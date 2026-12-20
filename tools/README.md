# tools/

**Two host-side scripts**, and that is deliberately all. This said "empty"
until the bridge arrived and then went on saying it; the rule has not changed,
only what qualifies.

| Script | What it does |
| --- | --- |
| `fm1_bridge.py` | read, restore and inspect a patch over MIDI SysEx; `describe`, `get`, `set`, `bench`, `save` |
| `fm1_patch_e7_to_e8.py` | rewrite a saved patch from the E7 layout to the E8 one, offline. `--selftest` proves the mapping without a device or a file |

The converter exists because the LFOs grew a ninth control (SLEW) *inside*
the per-LFO stride, which slid every global above them up by four and moved
`PATCH_MAGIC` to 0xE8 <!-- doc-check: history -->. The instrument refuses an E7 image rather than
migrating one: a migration is a code path that runs at boot on the one input
nobody can re-supply. Here it is a file in and a file out, on a machine with
a debugger.

    python tools/fm1_patch_e7_to_e8.py old.syx new.syx -v
    python tools/fm1_bridge.py load new.syx

## Where the tooling actually is

| Tool | Location | Why there |
| --- | --- | --- |
| pi32v2 clang 4.0.1 | `~/.jieli/toolchain` (WSL) | Dinghy's `build.sh` default; keeps 136 MB of vendor binaries out of the tree |
| JieLi AC79 SDK | `~/fw-AC79_AIoT_SDK` (WSL) | Dinghy's default; 1.1 GB |
| Pillow venv | `~/.jieli/venv` (WSL) | needed by Dinghy's build and host mode |
| `fm1-emu.exe` | `references/fm1-emu/target/release/` | cargo build output, stays with its source |
| Our scripts | `scripts/` | small, text, version-controlled |

Install the first three with `scripts/setup-wsl-toolchain.sh` (idempotent) and
check them with `scripts/verify-toolchain.sh`.

## Upstream tools worth knowing about

Not installed — listed so they are findable when needed.

| Tool | Where | For |
| --- | --- | --- |
| `fm1_identify.py` | `references/lunar-modulator/tools/` | read model, firmware version and flash ID from a connected FM-1. Verified on hardware upstream. **First thing to run when a device arrives.** |
| `fm1_install.py` | `references/dinghy/tools/` | install a `.fwsc` over USB. **Do not run** until the gate in `docs/FIRMWARE_SAFETY.md` is satisfied. |
| `tools/disasm.py`, `probes/` | `references/fm1-emu/` | pi32v2 disassembly and differential ISA probes |
| `jl-uboot-tool`, `jl-misctools` | kagaimiq, not cloned | mask-ROM boot and `.fwsc` container parsing |
| FM-1-Transporter | kurogedelic, not cloned | full 1 MiB flash read/write over USB |

## If something does end up here

Keep binaries out of git — `.gitignore` already excludes `tools/toolchain/` and
`tools/*/bin/`. Prefer a script in `scripts/` that fetches and verifies a tool
over committing the tool itself.
