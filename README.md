# MotorStorm: Pacific Rift — Linux static recompilation (work in progress)

A personal port of the PS3 game *MotorStorm: Pacific Rift* (EU, BCES00129, v1.00) to native
Linux x86-64 with [ps3recomp](https://github.com/sp00nznet/ps3recomp), rendering through
ps3recomp's Vulkan backend.

**No game or firmware data is in this repository**, and none may be added. You need your own
disc and a decrypted `EBOOT.ELF` from it; the build lifts the game on your machine. The
`.gitignore` is an allowlist for that reason.

## Status
The port builds, plays the intro in a Vulkan window and has rendered a character-selection-like
screen. The user navigated using keyboard input and reports reaching a race, but severe rendering
corruption prevented finishing it. Menu text is missing, and the main menu has not been clearly
identified. The working Vulkan surface-format fix is currently an uncommitted change in the local
ps3recomp checkout. See [NOTES.md](NOTES.md) for the evidence and working log.

## Layout
| Path | What |
|---|---|
| `port/` | The game project (from ps3recomp's template) plus the port's own code: `wws_pm_register.c` (Wws_Job SPURS policy module), `libsre_lle.cpp` (optional firmware LFQueue LLE) |
| `tools/` | Analysis helpers (HLE import coverage, SPU image / job-module inventory) |
| `patches/` | Fixes to ps3recomp, kept as patches against upstream |
| `NOTES.md` | Working notes, phase by phase |

## Building (outline)
Generated inputs live next to this repo (ignored): `game/EBOOT.ELF`, `disc/`, `port/recompiled/`,
`port/spu/`, and optionally `fw_private/libsre/` (from your own firmware, see NOTES.md).
The exact commands are in NOTES.md, phases 3 and 4.

## Licence
MIT, see [LICENSE](LICENSE). The template files from ps3recomp keep ps3recomp's MIT notice.
Not affiliated with Sony Interactive Entertainment or Evolution Studios.
