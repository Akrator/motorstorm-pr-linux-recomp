# MotorStorm: Pacific Rift — Linux static recompilation (work in progress)

A personal port of the PS3 game *MotorStorm: Pacific Rift* (EU, BCES00129, v1.00) to native
Linux x86-64 with [ps3recomp](https://github.com/sp00nznet/ps3recomp), rendering through
ps3recomp's Vulkan backend.

**No game or firmware data is in this repository**, and none may be added. You need your own
disc and a decrypted `EBOOT.ELF` from it; the build lifts the game on your machine. The
`.gitignore` is an allowlist for that reason.

## Status
Work in progress: the game boots, the menus work and a race renders, but nothing has been played through
yet. Rendering fixes are kept in `patches/` as changes against ps3recomp, and the runner enables the ones the
race needs by default. See [NOTES.md](NOTES.md) for the evidence and working log, and
[ROADMAP.md](ROADMAP.md) for what is planned next.

| Area | State | How it was checked |
|---|---|---|
| Build: lift and compile on Linux x86-64 | Works | Local builds |
| Vulkan window on Wayland | Works | On screen (patch 0013) |
| Intro video | Works | On screen |
| Menu text and layout | Works | On screen (patch 0014) |
| Keyboard input, menu navigation | Works | On screen; SDL uses physical key positions (on QWERTZ, **Y** confirms, arrows move) |
| Entering a race (Free Play, Kanaloa Bay) | Works | On screen and in scripted headless runs |
| Race exposure (was a nearly white picture) | Works | On screen; patch 0015, default on (`PS3RECOMP_ENG_WRITEBACK_SMALL=0` disables) |
| Race motion blur (was a grainy background) | Works | On screen; patch 0016, default on (`PS3RECOMP_FP_HR_ALIAS=0` disables) |
| Right edge of the race picture (was a dark strip) | Works | On screen; patch 0017, default on (`PS3RECOMP_ENG_SAMPLE_SUBRECT=0` disables) |
| Exhaust, dust and smoke particles (were black boxes) | Works | On screen; patch 0018 (Vulkan 3D textures), default on (`PS3RECOMP_VK_TEXTURE_3D=0` disables) |
| Race brightness, contrast and sky (were dark and flat) | Works | On screen and against an RPCS3 reference; patch 0023, default on (`PS3RECOMP_FP_SRGB_MRT_MASK=F` disables) |
| Race HUD size (timer, position and lap digits were tiny) | Works | On screen and against an RPCS3 reference; patch 0024 (cellFont em sizes), default on (`PS3RECOMP_FONT_EM_SCALE=0` disables) |
| Texture sharpness | Improved | On screen; patch 0019: the game's LOD bias and 16x anisotropic filtering, default on (`PS3RECOMP_ENG_LOD_BIAS=0`, `PS3RECOMP_VK_ANISO=0` disable) |
| Ground texture resolution | Improved | Sharper with `PS3RECOMP_RES_SCALE=2` (patch 0022); at the native 1265×711 it still looks low-resolution |
| Driving a full race to the finish | Untested | Only the start and a few seconds of racing |
| Other tracks, vehicles, weather and time of day | Works headless | All 16 tracks load and race at 29.5–30 fps paced with the opt-ins below, no errors; on-screen check pending |
| Race shadows (near cascades were missing) | Works headless | Patch 0035, opt-in `PS3RECOMP_VK_RECT_CLEAR=1`: scissored clears no longer wipe the whole shadow atlas; bike, palm and tree shadows visible |
| Long sessions | Works headless | 11.5 min at 30 fps with no crash or hang; a ~4 MB/min leak fixed by patch 0034, opt-in `PS3RECOMP_SPU_CTX_FREE=1` |
| Festival (career), time trial, split screen | Untested | |
| Audio | Works | Heard on the host (output configuration fixed in patch 0004) |
| Game controller | Works in tests | SDL game controllers (Xbox, DualShock, DualSense, …), hot-plug and rumble; face buttons by position (bottom = Cross). The game turns on pressure and motion-sensor mode; analog L2/R2 now keep their pressure (patch 0036, tested through a virtual SDL controller). On-screen test with a real pad pending |
| Save data | Works | The character creation screen appears only on the first launch; later launches load the saved profile |
| Race loading time | Works | About 10 s instead of 100 s in headless runs; patch 0020 (real `sys_lwcond` wake-ups), default on (`PS3RECOMP_LWCOND_WAKE=0` disables) |
| Performance and frame rate | Improving | Headless race: ~3 → ~27 fps while racing, intro ~50 (draw batching, render-pass merging, FIFO kicks on put, fragment-program memo, depth read on the GPU; patches 0025–0028, default on). Opt-in: async batch flushes, vertex range remap, batched colour copies and a cross-frame vertex cache (patches 0029–0032: `PS3RECOMP_VK_ASYNC_FLUSH=1 PS3RECOMP_VTX_RANGE_REMAP=1 PS3RECOMP_VK_BATCH_COLOR_COPY=1 PS3RECOMP_VTX_CACHE=1`, ~34 fps unpaced on Kanaloa Bay). With `SPU_MFC_LOOKUP_CACHE=1` and `PS3RECOMP_ENG_COLOR_REINTERPRET=1` (patch 0035) as well: 37.5–41.8 fps unpaced, a steady 30 paced on every track |
| Frame pacing and game speed | Works | Races run at 30 fps and the race clock keeps real time, as on the console: the GPU waits at the game's vblank semaphore, every vblank reaches its handler and vblanks tick at 59.94 Hz (patch 0033; default on, `GCM_SEMA_ACQUIRE=0`, `PS3RECOMP_GCM_VBLANK_EACH=0`, `PS3RECOMP_VBLANK_EXACT=0` disable). Below 30 fps a race slows down, as on the console. 60 fps would need a patch to the game's time step |
| Higher resolutions than 1280×720 | Works | On screen at 2× (2560×1440 internally); patch 0022, opt-in: `PS3RECOMP_RES_SCALE=2` (1–4). Shadow maps and small buffers stay at native size (`PS3RECOMP_RES_SCALE_FILTER=all` scales everything) |
| Trophies | Untested | |
| Online play | Not supported | Runs offline (`cellNetCtl` not initialised) |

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

## Acknowledgements
Developed with help from Claude (Anthropic) via [Claude Code](https://claude.com/claude-code); commits it
contributed to carry a `Co-Authored-By: Claude` line.

## Licence
MIT, see [LICENSE](LICENSE). The template files from ps3recomp keep ps3recomp's MIT notice.
Not affiliated with Sony Interactive Entertainment or Evolution Studios.
