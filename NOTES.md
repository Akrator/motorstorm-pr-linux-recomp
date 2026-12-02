# MotorStorm: Pacific Rift (EU), ps3recomp port: working notes

## Phase 0: setup (2026-11-28)
- ps3recomp @ e85647a3. venv at `ps3recomp/.venv` (Python 3.14.10).
- Host gaps found and worked around without sudo:
  - `ninja` isn't installed system-wide (the shell only has an alias), so it's pip-installed in the venv. Put `ps3recomp/.venv/bin` on PATH.
  - No Vulkan headers (only the loader `.pc` exists), so Khronos Vulkan-Headers are cloned to `work/deps/Vulkan-Headers`
    and passed via `-DPS3RECOMP_VULKAN_INCLUDE_DIR=…/work/deps/Vulkan-Headers/include`.
    (Alternative: `sudo pacman -S vulkan-headers`.)
- **Toolkit fix:** `CMakeLists.txt` target `test_vulkan_direct_present` was missing
  `${PS3RECOMP_VULKAN_INCLUDE_DIR}` in its include dirs (its sibling `test_vulkan_backend_smoke`
  has it). This broke the build whenever the headers weren't in /usr/include. One-line fix, uncommitted.
- Runtime: `ps3recomp/build/libps3recomp_runtime.a` built, Release, `PS3RECOMP_RSX_VULKAN=ON`.
- Baseline: 187/187 `tools/test_*.py` pass (they must run *without* `python -I`). C test binaries:
  2 pass; `test_vulkan_direct_present` needs CLI args (not a failure). ctest has no registered tests.

## Phase 1: disc and binary
- Disc extracted to `work/disc/` (13 GB incl. PS3_UPDATE/PS3UPDAT.PUP).
- TROPDIR: `NPWR00214_00`. USRDIR: `EBOOT.BIN`, `ms2.psarc` (4.8 GB asset archive),
  `audio/`, `gui/video/*.bik` (50 Bink videos), `gui/fonts/*.ttf` (8).
- No `.sprx`/`.self` modules on the disc.
- EBOOT.BIN was a retail SELF (key_revision 0x0001). Decrypted with `rpcs3 --decrypt` into
  `work/game/EBOOT.ELF` (sha256 bbb7fe2545e54847483439f59cda54e907db23a111d7afe9a1b655624886b287).
- RPCS3 has FW 4.93 installed (`~/.config/rpcs3/dev_flash`) for reference runs.

## Phase 2: static analysis
### Loader (`analysis/ppu_loader.log`)
- Entry OPD 0x107b8d8 → code 0x10230, TOC r2 = 0x109fbf0.
- OPD 0x107b8c8 (size 0x1c328): 14,437 descriptors, 11,722 unique functions.
- Segments: RX 0x10000 (filesz 0x1018ac8); RW 0x1030000 (filesz 0x2066c4, memsz 0x4206a8).
- `.text` 0x10230–0xCBDD68; import stubs 0xCBDD9C–0xCC0DDC, giving lifter `--code-end 0xCC0DDC`.
- `find_functions.py` heuristic: 25,675 functions (`analysis/functions.json`); every OPD address is confirmed a start.
  The lift uses the OPD list (the docs call it authoritative) and leaves the lifter to promote bl targets.

### Firmware imports: 386 across 25 libraries (`analysis/hle_coverage.md`)
- 307/386 (79.5%) have handlers: 269 in the generated `ppu_hle_nids.cpp` table, plus 38 registered by name
  at runtime (`ps3_hle_register_ctx`: sys_net, sysPrxForUser, sys_fs, `_cellGcmInitBody`).
  Note: the generated table alone *under-reports* coverage.
- Missing, by expected importance:
  - **Likely boot-relevant:** cellFont ×6 (cellFontEndLibrary, RenderSurfaceInit/SetScissor,
    GetCharGlyphMetrics, plus 2 unnamed), cellFontFT InitLibraryFreeTypeWithRevision,
    cellSpurs LFQueue ×2 (`_cellSpursLFQueuePushBody`, `cellSpursLFQueueDetachLv2EventQueue`),
    cellGcmSys `_cellGcmFunc15`, cellSysutil `cellSaveDataListAutoSave`.
  - **Peripheral:** sys_io keyboard ×3, cellKey2char ×1, cellVoice ×2, sceNpTrophy GetTrophyIcon.
  - **Online / media features (stub-to-error is fine initially):** sceNp ×36, sceNp2 ×6, cellSearchUtility ×8,
    cellPhotoUtility ×3, cellJpgEnc ×6, sys_net show_ifconfig.

### SPU (`analysis/spu_inventory.md`)
- 26 embedded SPU ELFs (`spu/images/`), 927 KB:
  - `binkspu.elf` (Bink video), `spu/msngSPURS_MP3` (MP3 decoder on SPURS),
    `edgezlib_inflate_task.spu.elf` (Edge zlib, run as SPURS taskset "edgeDecompressorTaskset"),
  - 17 × `mstream_dsp_*.pic` (MultiStream audio DSP effects: reverb, EQ, compressor, i3dl2, …),
  - 6 unnamed, larger images (#20–25, 59–150 KB). #20/#21 *contain* C0DEC0DE job modules at
    +0x80; #22–25 have entry 0x3080 (a SPURS-task-like layout). Identity TBD.
- 31 `C0DEC0DE` SPU job modules (WWS/Edge-style job format) in the EBOOT's data, extracted to `spu/jobmods/`.
  Header = 4×ila | entryOffset | imageSize | f3 | f4 | 0xC0DEC0DE. Unlike LBP's, f3/f4 aren't zero.
- Strings show the SPU usage model: SPURS tasks/tasksets (`cellSpursCreateTaskset`, `CreateTask`,
  `JoinTaskset`), SPURS LV2 event queues, raw SPU threads for MultiStream (`sys_spu_thread_connect_event`,
  `write_spu_mb`), spu_printf server. Middleware markers: Havok (65 refs), Edge (63+14), Bink.
  The SPUs are clearly load-bearing (audio, decompression, video, job-based compute).
- `spu_ident.py` reports 0 images (it wants unstripped input). Not identified against the middleware DB yet.

### REA
- **REA can't analyze this binary.** Its Ghidra PPC64 lane admits only the ELFv2 ABI, while PS3 is ELFv1
  with function descriptors. Hopper, IDA and Kuna have no PowerPC lane, and the installed Ghidra is 12.1.4
  (REA wants ≥12.2), though the ABI is the real blocker. Session opened and closed with no evidence produced.
  Plan: use ps3recomp tools for the PPU analysis, and REA later on the native x86-64 port (gdb/rizin, call tracing).

## Phase 3: lift
- **PPU:** `ppu_lifter.py EBOOT.ELF --functions analysis/EBOOT.functions.json --hle-stubs analysis/EBOOT.imports.json
  --code-end 0xCC0DDC --chunks 64 -j 32 -o port/recompiled/` (125 s; `lift_ppu.log`).
  Result: 39,469 functions lifted (OPD seeds plus promoted bl/branch targets), 12,443 unique call targets,
  791 jump-table dispatchers / 6,479 case targets. **0 `TODO ppu` (unsupported-instruction) markers.**
  65 files, 1.6 GB, about 370–420k lines per chunk.
- **SPU ELFs:** `build_spu_workloads.py --input EBOOT.ELF --lifted spu/lifted …`: 26/26 registered,
  complete=True (`lift_spu.log`, `spu/lifted/inventory.json`).
- **SPU job modules:** `lift_jobmods.py --engine-elf EBOOT.ELF --out spu/jobmods_lifted --register …/jobmods_register.c`.
  31 modules, 5,413 functions, registered as verified streamed regions (image ids 200–230).
  `jobmod_576019cad526_e12040` (105 KB, entry 0x16040, the same code as SPU ELF #20) has 308 "unsupported":
  **all `.word` data** (ASCII text inside a scanned range), not real instructions.
- `port/spu/` = symlinks to `spu/lifted/spu_*` + `spu/jobmods_lifted/jobmod_*` + both registration TUs.

## Phase 4: build
- Configure: `CC=clang CXX=clang++ cmake -S port -B port/build -G Ninja -DCMAKE_BUILD_TYPE=Release
  -DPS3RECOMP_DIR=… -DPS3RECOMP_RSX_VULKAN=ON -DPS3RECOMP_VULKAN_INCLUDE_DIR=…/deps/Vulkan-Headers/include`.
  clang is required for the SPU musttail dispatch path. Configure found 65 lifted sources, 57 SPU images,
  a generated HLE table and glslang 16.6.0 (guest shader programs available).
- Run plan: `PS3_VFS_ROOT=work/disc PS3RECOMP_VK_GUEST_PROGRAMS=1 PS3_TITLE="MotorStorm" port/build/<exe> work/game/EBOOT.ELF`.
- Build 1: **OK**, 238 s, 0 errors, `port/build/MyGameRecomp` (251 MB). `-j24` peaked well under RAM (112 GB free).

## Phase 5: boot loop
### Boot 1 (`runs/boot1.log`): no policy module
Startup runs: CRT/TLS, 17× cellSysmodule loads, VideoOut 1280x720, **SPURS "MotorStorm2" (5 SPUs)**,
cellGame BootCheck, FIOS 1.3.0 + mediathreads, **Vulkan window on RX 7900 XTX** (guest programs on),
opens `/dev_bdvd/PS3_GAME/USRDIR/ms2.psarc`. Problems seen:
1. `wid=0/1/2 PM NOT LIFTED (fp=0x093FC7EE6C9F7E84 size=11520)`: the three "Wws_Job" workloads
   (EvoDefault, EvoHigh) use a raw SPURS policy module at EA 0x00FFCC80 that isn't an ELF, so no scan finds it.
2. `CAN'T FIND A SUPPORTED AUDIO RESOLUTION`: the game reads the modes from `cellAudioOutGetDeviceInfo`
   and finds none, so it skips `cellAudioOutConfigure` (see the external reference below for the cause).
3. titleId is reported as `BLES00000` (a placeholder; PARAM.SFO is BCES00129). Cache dir `/dev_hdd1/cache/BLES00000`.

### Fix 1: lift the Wws_Job policy module (game-specific, in `port/`)
- Cut 0x2D00 bytes at file offset 0xFECC80. sha256 145395f1…dfd0d. `SPU_DUMP_MISS` dump of the guest bytes is identical.
- `wrap_spu_elf.py --base 0xA00 --entry 0xA00`, then `spu_lifter.py --auto-functions --symbol-prefix wwspm_`: 187 funcs, 0 unsupported.
- `port/wws_pm_register.c` (constructor, fp 0x093FC7EE6C9F7E84, image id 'WWSP'), added to `port/CMakeLists.txt`.
- Side note: `spu_workload_fingerprint` uses offset basis 1469598103934665603 (one digit short of standard FNV-1a's
  14695981039346656037). It's consistent across all tools and registrations, so harmless, but a standard FNV
  won't reproduce the fingerprints.

### Boot 2 (`runs/boot2.log`): policy module resolved
- `wid=0/1/2 PM resolved`. psarc opened.
- **Blocker:** SPURS task 0 (taskset 0x10493480, entry EA 0xF98780 = `edgezlib_inflate_task.spu.elf`) sits in
  WAIT_SIGNAL forever. The PPU thread blocks in `cellSpursEventFlagWait` (flag 0x10494D80, bit 0x0001).
- Cause (inferred, consistent with the coverage table): the game feeds the task through a SPURS LFQueue
  (q=0x10494E00, buf=0x10494E80, size 32, depth 12, dir 3 = PPU→SPU). `_cellSpursLFQueuePushBody` (NID 0x8a85674d)
  **has no handler**, so the push is faked as CELL_OK: no data, no signal.
- Needed (a general toolkit gap → `libs/spurs/cellSpurs.c` + test): a guest-accurate PPU-side push into the
  big-endian CellSyncLFQueue line (pop1/push1 counters, bs[] slot states, buffer at +0x18) matching what the
  lifted SPU consumer does with GETLLAR/PUTLLC, plus signalling the waiting task via eaSignal (+0x70).
  The init comment in cellSpurs.c says the bs[]/v1 state machine "is not guessed at", so this needs RE of the consumer.

### External reference: papand7/Motorstorm-PacificRift-Recompilation (read-only, cloned to scratchpad)
- A Windows port of the **same EBOOT** (its `tools/audit_public.py` lists our ELF's sha256 bbb7fe25…b287), on a
  forked ps3recomp v0.15→v0.17. The README claims menus and full races work.
- **No licence for its own code** (only third-party notices), so: use it for facts and a roadmap, don't copy code.
- Its notes confirm our path in order: PM not lifted → WAIT_SIGNAL because of the missing LFQueue PushBody producer
  (`docs/RESEARCH.md`, "direction-3 LFQueue") → audio: `cellAudioOutGetDeviceInfo` writes modes at +6+4k but the game
  reads +8+8k (`docs/UPSTREAM_INTEGRATION.md` ~l.1077). Their fork also carries local fixes for FIOS, Bink and cellFont.

### Fix 2: SPURS LFQueue producer via libsre LLE + wake bridge (`port/libsre_lle.cpp`)
- `libsre.sprx` from the user's own RPCS3 FW 4.93 install, decrypted with `rpcs3 --decrypt` into `work/fw_private/`
  (gitignored, never published). Relocated with `lift_prx.py --base 0x02000000` (TOC 0x02039AB0). Lifted with
  `ppu_lifter.py --raw --toc 0x02039AB0 --hle-stubs out/libsre_hle_stubs.json --symbol-prefix libsre_ --single-file`
  (440 functions; its 32 imports become HLE calls). The single-file output is C++ despite the `.c` name.
- At boot (`ps3_load_prx_modules`, before `ppu_hle_init`, and the first NID registration wins): the image is loaded at
  0x02000000, all 440 functions are registered, and NIDs `_cellSpursLFQueueInitialize` (0x011EE38B → 0x02017134) and
  `_cellSpursLFQueuePushBody` (0x8A85674D → 0x020171B8) are bound with r2 switched to libsre's TOC.
  Attach/DetachLv2EventQueue stay HLE: the firmware versions use syscalls 182/191/192 on the real SPURS SPU thread group.
- Firmware Initialize builds the queue correctly (dir 3 = ANY2ANY at +0x24, buffer|1, slot words FFFF, eaSignal = owner).
- **Why the push failed:** PushBody → ANY2ANY completion (0x020035C8) → waiter-signal helper (0x0200439C) → wake callback
  0x020127CC (called indirectly; descriptor 0x0203163C) with (owner = SPURS|1, waiter = (wid<<8)|task). The callback looks up
  the taskset by workload id in the SPURS instance (0x020125D8) and gets INVAL → PushBody returns 0x80410914.
- **Root cause (toolkit):** `libs/spurs/cellSpurs.c` creates every HLE taskset with `/*wid*/0` and never enters it in the
  SPURS workload table, so the consumer records wid 0 (= the Wws_Job workload) and the firmware lookup fails.
  The proper fix belongs in ps3recomp (give tasksets real wids plus workload-table entries). Not done yet.
- **Bridge (port):** the address 0x020127CC is re-registered with `lfqueue_wake_callback`. It runs the firmware first, and only
  on INVAL for a SPURS-owned waiter resolves the taskset through the runtime (same SPURS at +0x60; task WAITING bit, else
  ENABLED bit) and calls `spu_taskset_signal_task`.
  Observed: the runtime's native WAIT_SIGNAL doesn't publish the guest WAITING bit (waiting=0, enabled=ready=task bit).
- **Toolkit change:** `spu_taskset_snapshot()` in `runtime/spu/spu_workload.{c,h}`, an accessor for the registered-taskset list,
  plus `tools/test_spu_taskset_snapshot.py` (PASS). Patch: `patches/ps3recomp-0002-spu-taskset-snapshot.patch`.
- Diagnostics: `LIBSRE_LLE_DUMPQ=1` (128-byte queue line around each call), `LIBSRE_LLE_TRACE=1`, `LIBSRE_LLE=0` (off).

### Boot 10 (`runs/boot10.log`): queue fixed
- 13 PushBody calls → CELL_OK; 8 wakes delivered; the edgezlib task cycles through WAIT_SIGNAL (it consumes work).
- New threads: AsyncRenderThread, Multistream PPU Update, avStream Process/MP3/FileRead, hkSpuUtil Helper (Havok),
  FpPadThread, Monitor Network, UpInterface, VoiceChat, Rumble. Fonts kab_plain.ttf and framdcn.ttf loaded.
- **No flip yet** (only SetFlipMode/SetVBlankHandler). Busy loops: event_queue_receive (q=17, Rumble thread), cellNetCtl
  GetState offline polling. Next: find what the render path waits on before the first flip.
- The game ignores SIGINT once it's this far; stop it with SIGTERM/SIGKILL.
- Still open: the audio-mode layout (cellAudioOutGetDeviceInfo), titleId placeholder BLES00000.

## Next step (first frame): session log

### Method: where is the main thread?
- `ptrace_scope=1` blocks attaching to a running game, so the game is launched *under* gdb
  (scratch `sample.py`: run, interrupt after ~50 s, sample `thread 1` repeatedly). Lifted functions are named
  `func_<guest address>`, so host backtraces are guest call chains. `PORT_DEBUG_TUS=ppu_recomp_NNN.cpp`
  (port CMake) adds `-g` to selected lifted chunks for line numbers and `ctx->gpr` reads.
- `PS3_HLE_TRACE=N` logs the first N HLE calls (N is a budget: `sys_time_get_system_time` is polled heavily and
  uses it up). `PS3_HLE_ARGS=<nid>` dumps r3..r10 for one import, which is the reliable way to check an ABI.

### Blocker 1: main thread spins in a glyph-atlas packer (`func_00584C20`, called from 005867A8 / 001E8058)
- Six samples, the same function; the control fields never change; the inner list walk is finite (30 nodes).
- The rect it places: glyph 'A' (0x41) with width 2.7e8 (0x4D80EAEA) and height 0 in a 2048x1024 atlas: it never fits.
- Root cause chain (all ps3recomp `libs/font/cellFont.c`, verified with PS3_HLE_ARGS on the game's calls):
  1. `cellFontInitLibraryFreeTypeWithRevision`, `GetCharGlyphMetrics`, `GetKerning`, `SetupRenderScalePoint`,
     `RenderSurfaceInit`, `RenderSurfaceSetScissor` and `EndLibrary` had no handler (faked CELL_OK).
  2. `OpenFontFile` / `OpenFontMemory` had the wrong argument order: the SDK is (library, path, subNum, uniqueId, **font**).
     The game passes the font in r7 and the HLE used r3 (the library) as the font.
  3. `CreateRenderer` lacked the config argument: the handle was written into the config struct.
  4. **Float arguments were lost:** the generic HLE call forwards only r3..r10, so `SetScalePixel`,
     `SetupRenderScalePixel/Point`, `SetEffectWeight/Slant` and `RenderCharGlyphImage` got garbage floats.
  5. `RenderCharGlyphImage`: floats take GPR slots in the PPC64 ABI, so metrics = r8 and transInfo = r9
     (observed r6 = r7 = 0x48 junk). The HLE wrote metrics/image through 0x48, and the title's transInfo stayed garbage
     (that's the packer's width). Also, the transInfo layout must be the SDK CellFontImageTransInfo
     (Image, imageWidthByte, imageWidth@+8, imageHeight@+C, Surface, surfWidthByte).
  6. `OpenFontFile` fopen()'d the raw guest path (`/dev_hdd1/...`). It now uses the PPU fs mapping
     (`ppu_fs_host_path`, exported from runtime/ppu/ppu_fs.cpp).
  7. Pre-existing crash: `stbtt_GetFontOffsetForIndex` returns -1 for non-font data and was passed to `stbtt_InitFont`
     (out-of-bounds read). It's now treated as an invalid font.
- Fix: context handlers (`cellfont_register_ctx`, wired in ppu_sysprx.cpp next to avconf) for the float functions
  and the render call; SDK argument orders; the missing functions. Test: `tools/test_font_hle_args.py` (also runs
  the existing font test, now with two extra stubs). Full suite: 189/189. Patch:
  `patches/ps3recomp-0003-cellfont-sdk-args-floats-missing-imports.patch`.
- Result: glyph metrics are real ('A' = 10x11, adv 8.1 at scale 18); the packer exits; save-data autoload
  (`TIMEATTACK`, new) runs; Bink IO/Audio threads start; the intro `gui/video/gui/gui_intro_eu.bik` is opened; a second
  SPURS taskset (0x0135D080, the video's) runs. **Still no flip.**
- Wake bridge refinement: with two tasksets having task 0 enabled, the wake is matched to the taskset whose task got
  the pushed queue as an argument (thread-local queue from the PushBody wrapper). All 8 wakes go to edgezlib.

### State after the cellFont fix (boot 30/31): where to continue
- **Main thread** now cycles through `func_005346A8` (via an indirect call from 00018518 < 00780170 < 00082358) and
  `func_00435EB0`, which polls `sys_time_get_system_time`. The positions vary between samples, so it's a running
  loop, most likely waiting on the intro video / a loading state.
- **Threads 50/51 are blocked in `sys_mutex_lock`** (guest 00C71238 and 00C6AA78). They appear with the Bink IO/Audio
  threads. Prime suspect for the next blocker: a mutex whose owner never unlocks, or an HLE/LV2 mutex semantics gap
  (recursive/attr), or a Bink SPU job (taskset 0x0135D080, binkspu.elf) that never completes.
- Still open and possibly relevant to the video: the audio-mode bug (`CAN'T FIND A SUPPORTED AUDIO RESOLUTION`, so
  no `cellAudioOutConfigure`). Bink Audio may wait on audio output that was never configured.
- Next steps, in order: (1) find the owner of the two mutexes (runtime mutex logs / the guest call chain of 50/51) and
  what the main loop at 005346A8 polls for; (2) check that the Bink SPU taskset makes progress (`spu_workload` logs for
  taskset 0x0135D080); (3) fix the cellAudioOutGetDeviceInfo layout so audio gets configured.

### Session: two helper agents + main thread investigation
**Workflow:** the ps3recomp fixes (0001-0003) are now committed on a local branch `motorstorm-local` in `ps3recomp/`
(never pushed; upstream stays clean). Helpers worked in git worktrees branched from it, and their commits were
cherry-picked back. Full suite: 191/191.

**Helper A: audio-out device info (patch 0004).** Evidence from the lifted code: `func_0043847C` (ppu_recomp_004.cpp
~l.283840) reads `availableModeCount` at +1 and modes at **+8 + 8k** (type +0, channel +1, fs +2). The runtime wrote 4-byte
modes at +6 + 4k (no latency u16, no layout u32), so no LPCM mode matched. Fixed in `libs/misc/cellAvconfExt.{c,h}`
(LPCM 48 kHz 2ch + 5.1; 8ch no longer offered, matching GetSoundAvailability). Test `tools/test_audio_out_device_info.py`.
**Result:** the "CAN'T FIND A SUPPORTED AUDIO RESOLUTION" message is gone, and `cellAudioOutConfigure` + `cellVideoOut Configure` are called.

**Helper B: taskset workload ids (patch 0005).** Tasksets get wids from the AddWorkload allocator plus a wklInfo
entry (arg = taskset EA, addr = 0, priorities, state 2, enabled bit) and +0x74. The coordinator skips taskset workloads.
Test `tools/test_spurs_taskset_wid.py`. Boot: tasksets now get wids 1/4/6/7 (4 tasksets, 2 SPURS instances
0x1003F180 and 0x10EFA300). **But the firmware wake lookup (libsre 0x020125D8) still returns INVAL:** the bridge handled all 8
wakes. Most likely it also checks wklInfo.addr (taskset PM address, 0 here) or state. **Keep the port bridge.**

**Main investigation (step 1/2/3):**
- The "blocked mutex" threads were transient: `MUTEX_WATCH=1` reports no wait > 5 s. Not the blocker.
- The intro video `gui_intro_eu.bik` is read **once** (256 KB, the BIKi header) and never again.
- binkspu.elf (taskset 0x0135D080 in the earlier run) is NOT stuck: it cycles on its event flag (1554 sets, never "sleeping").
- **The real wait:** the "Multistream PPU Update Thread" (guest tid 15, entry 0x0108D430) blocks in `cellSpursEventFlagWait`
  on flag **0x0140F000** (pattern 0x0001). It was answered 9 times, then never again. It's set by an SPU workload,
  presumably the MultiStream SPU side (msngSPURS_MP3 / mstream_dsp_* images). The audio fix didn't change this.
- `cellAudioPortStart` is called twice; `cellAudioSetNotifyEventQueue` (imported) is never called.

**Next steps:**
1. Find which SPU task/workload sets EF 0x0140F000 (EF_ADDR/taskset of the flag; which image runs there) and why it stops
   after 9 rounds: input starvation (avStream MP3 data / file reads), a lost wake, or an audio-port tick it waits for.
2. Check why Bink reads the .bik only once (Bink IO thread: blocked on what?), possibly downstream of 1.
3. Optional: make the firmware wid lookup succeed (fill wklInfo.addr with a plausible taskset PM EA and check what
   0x020125D8 tests), then retire the bridge.

### Session: MultiStream blocker found (not yet fixed)
- Flag 0x0140F000 (static .bss address, the same every run) = SPU→PPU "done" flag of taskset 0x0140D680 (SPURS 0x10EFA300, wid 4).
  Handshake: the PPU `_SendSignal(taskset, 0)`; the SPU task (msngSPURS_MP3, entry EA 0xF83A00, image id 283218738) works,
  then sets 0x0140F000. The PPU→SPU flag 0x01413100 also exists.
- **Root cause:** the SPU task dies: `[spu] img=283218738 branched into unlifted LS 0x38790 (lr=0x03CF8) -- ending the job`.
  The audio engine DMAs a position-independent DSP module (mstream_dsp_*.pic; six of them share the entry prologue at
  0x90) into its LS at 0x38700 and calls it. Our lifts of those modules sit at their ELF base, so nothing exists at 0x38790.
- **Fix plan:** lift each mstream_dsp_*.pic with `spu_lifter.py --reloc` at a canonical non-zero base and register it with
  `spu_overlay_register_region_reloc(content_ea, span, canon, image_id)` (runtime/spu/spu_channels.c). content_ea must
  equal the task's MFC GET source; confirm it with `SPU_DMATRACE=<image id>` (it takes an IMAGE ID, e.g. 283218738,
  not 1). Likely the module's code segment inside the EBOOT image (0x10000 + file offset of the segment).
- Helpers C (firmware wid lookup) and D (PARAM.SFO title ID) were launched in worktrees `ps3recomp-wid-lookup` and
  `ps3recomp-titleid`. Check their branches (fix/firmware-wid-lookup, fix/param-sfo-titleid) and the patches in the scratchpad
  (helperC/, helperD/). Review, cherry-pick onto motorstorm-local, run the suite, export as patches 0006/0007.

### Session: DSP modules relocatable + helpers C/D (patches 0006-0008)
- **MultiStream crash, cause found:** the SPU task copies a 12 KB bundle of position-independent DSP modules
  (mstream_dsp_*.pic code segments, vaddr 0x80) from heap memory into LS (e.g. 0x35F00) and calls into them.
  Identified by searching the logged LS words: filter at bundle+0x2880, entry 0x38790.
- **Toolkit (patch 0006):** `spu_overlay_register_embedded_reloc(code, span, canon, image_id)` in
  runtime/spu/spu_channels.c: a module found by its code bytes at any 16-byte-aligned offset of a GET, verified over the
  whole span, mapped as relocatable resident code. Test `tools/test_spu_overlay_embedded.py`.
- **Port:** `tools/lift_pic_modules.py` (committed; its output `spu/pic_lifted/` embeds game code, so it's ignored and
  symlinked into `port/spu/`) lifts all 17 modules with `--reloc` at canon 0x20080, adding entry points: vaddr+0x10 (0x90)
  plus each first instruction after a `bi $lr`. `port/CMakeLists.txt` picks up `spu/pic_register.c`.
  Regenerate: `python tools/lift_pic_modules.py --ps3recomp ../ps3recomp --images spu/images --out spu/pic_lifted`.
- Some entry points are still missed (e.g. multi_compressor_TD +0xBF0), and the extra starts make aux_send/i3dl2/reverb
  lift 20/1/4 data words as code (harmless if never reached). **Run with `SPU_INTERP_UNLIFTED=1`**: unlifted targets that
  hold code are interpreted and rejoin lifted code (e.g. 0x36E70 → lifted 0x36F38).
- **Remaining MultiStream stop:** the task now halts on a zero word at LS **0x19800**: `synthesised stop 0x0000`.
  0x19800 is the target of a separate 0x200-byte GET from the heap (another runtime-loaded code piece). Check that GET's
  timing (`SPU_DMATRACE=283218738`) and whether it is overwritten or not yet loaded when called. The handshake is still
  answered only 9 times.
- **Helper C (patch 0007):** the firmware lookup itself was fine. The SPU task builds the waiter id from SpursKernelContext
  `wklCurrentId` (LS 0x1DC), which `spurs_pm_build_context` never wrote (always 0). It now writes 0x1DC (wid) and
  0x1D8 (uniqueId). **Result:** the firmware wake succeeds; the port bridge no longer fires (0 fallbacks, 16 pushes OK).
  The bridge stays as a logged fallback.
- **Helper D (patch 0008):** cellGame reads TITLE_ID/TITLE/VERSION/... from `<vfs>/PS3_GAME/PARAM.SFO` (robust parser,
  sanitizer test); precedence `cellGame_set_title_id` > `$PS3_TITLE_ID` > SFO > BLES00000. **Result:**
  `titleId='BCES00129'`. Cache/save paths move to BCES00129. GetParamInt now returns real values
  (PARENTAL_LEVEL 7, RESOLUTION 55, SOUND_FORMAT 791).
- Toolkit `motorstorm-local` = patches 0001-0008; suite 194/194.

### Session: LS 0x19800 investigated
- The only load into LS 0x19800 is one 0x200-byte GET from heap 0x13163D00 (the address is the same every run) at task start; the
  task runs once (no restart) and halts much later on a zero word there.
- `PPU_WWATCH=0x13163D00 PPU_WWATCH_LEN=0x200 PPU_WWATCH_MAX=100000`: that buffer is **live audio data**, not code:
  zeroed by the main thread (guest fn 0x00701250, lr 0x005D9678), flag bytes = 1 from fn 0x0071C6D0, then ~98k writes from the
  Multistream PPU Update Thread (tid 15, fn 0x00701250, lr 0x0071856C). Loading it into LS as data is normal.
- **So the bug is a bad branch target:** the task jumps into a data buffer. Prime suspects, both introduced this session:
  (a) the relocatable DSP-module path: `reloc_delta` applied to pc-derived addresses / returns across lifted↔relocated
  code; (b) the interpreter fallback (`SPU_INTERP_UNLIFTED=1`) for missed entries (e.g. multi_compressor_TD +0xBF0 at LS
  0x36E70), whose return path rejoins lifted code ("drain-resume return_pc=0x044E0 at lifted entry 0x36F38").
  Next: capture the branch that reaches 0x19800 (the SPU pc history / lr at the halt: the runtime prints "last dispatched PCs" for
  unlifted branches; add the same for synthesised stops if needed) and check whether it comes from relocated or interpreted code.
  Helper A (complete PIC entries, removes the interpreter from this path) and Helper B (guest WAITING bit) are running.
- **Helper B (patch 0009):** `spu_taskset_wait_signal` now marks the task WAITING in the guest taskset while parked
  (RUNNING cleared while parked and restored after, READY kept, no WAITING if a signal is already latched) and clears it
  on resume, under the lock-line with a coherency notify. A task's exit also clears its SIGNALLED/WAITING bits.
  Test `tools/test_spurs_taskset_waiting.py`; suite 195/195. Boot 50: 16 pushes OK, bridge 0, no firmware wake errors,
  no PM-not-lifted. The MultiStream handshake is unchanged (still 9 rounds).
- **Helper A (patch 0010 + tools/lift_pic_modules.py):** the DSP modules' e_entry fills a descriptor {init fn, process fn, 1}
  built with a PC-getter (`brsl` + `sf` delta + `ila`/`a`). `find_spu_functions.py` follows that data flow and, with `--pic`
  (passed automatically by `spu_lifter.py --reloc`), bounds code before the constant pool. The old "0xBF0" was a FILE
  offset: the missed entry was multi_compressor_TD's process fn at vaddr **0xB70**; also multi_compressor 0xB18 and
  pitchshift 0x1888. All 17 modules lift with 0 unsupported. lift_pic_modules.py no longer uses the after-`bi` heuristic.
  (Note: its port-side edit was swept into commit 9a6a47d by a `git add -A` while helper A was still working; it is
  consistent with patch 0010 now.) Suite 196/196.
- **Boot 51 (no SPU_INTERP_UNLIFTED):** 0 unlifted branches; the interpreter is no longer needed. **But the task still halts at
  LS 0x19800** (synthesised stop on a data buffer). So the interpreter hand-off was NOT the cause. Next: find the branch that
  targets 0x19800. Candidates: a pc-relative pointer computed by relocated module code with a wrong `reloc_delta`, an indirect
  call through a slot loaded from data, or a stale return. Approach: add the "last dispatched PCs" + lr dump to the
  synthesised-stop path (as the unlifted-branch path has), or trace `SPU_DMATRACE` + branch history for img 283218738.

### Session: origin of the jump to LS 0x19800
- Toolkit patch 0011 (diagnostic): a synthesised stop now prints lr, the pc history, reloc_delta and the resident spans.
- Boot 52: `lr=0x081F0`, so the call site is 0x081EC = `bisl $r0, $r61` (indirect call) in the MultiStream task's own code
  (msngSPURS_MP3, lifted function 0x81A8). `$r61` is loaded from **LS 0x3BBB0** (`spu_ls_read128(ctx, 0x3BBB0)`).
- `SPU_LS_WATCH=0x3BBB0`: exactly **one** write, by the task itself at pc 0x07784 (lr 0x07E9C): `00019800` x4.
  So **the task deliberately uses LS 0x19800 as a code slot**: it GETs 0x200 bytes from heap 0x13163D00 into 0x19800 and
  later calls it. Not a relocation bug (the reloc_delta seen at the stop is just left over from the last filter call).
- **The real gap:** when the task fetches it, the heap buffer holds only zeros. It was expected to contain a small SPU code
  piece. Later the same region is written ~98k times by the Multistream PPU Update Thread (lr 0x0071856C), so either the
  PPU never copied the code there (a load step that failed silently: file/psarc read, an HLE call returning OK without doing
  anything, a missing PRX/resource) or the task got a wrong source EA.
- **Next:** (1) find where the task gets the EA 0x13163D00 (its args/descriptor at task creation: CreateTask arg
  `00000000 0140D600 00000000 0140F000`; the LS words at 0x35880/0x35900/0x39780 from the first GETs), (2) find which
  PPU code is supposed to fill that buffer with code (search the EBOOT for a 0x200-byte SPU code blob candidate; watch the
  buffer with `PPU_WWATCH` from process start and look for a copy routine or a file read that never happens; check FIOS/psarc
  reads near the MultiStream init for errors), (3) compare with the buffer at 0x13163F00 (also zero) and 0x13163500.

### Session: why LS 0x19800 was empty → firmware MP3 plugin (MultiStream runs)
- The task's parameter block 0x0140D600 points to a state block at **0x0140D380** (static) holding every heap address the
  task uses: +0x00 0x1306AB80 (0x880 GET), **+0x1C 0x13163D00 (the 0x200 code-slot source)**, +0x3C 0x13163500,
  +0x58 0x58000000 (the runtime's audio window = cellAudio output), +0x68/+0x6C 0x13164180/0x1316A180 (DSP-module region).
- 0x13163D00 stays all-zero for 40 s (the ~98k update-thread writes are zeros). The call through LS 0x3BBB0 at 0x81EC is
  unconditional in function 0x81A8 (a stage callback; the preceding block calls another slot via $r49 the same way).
- **Root cause:** `[fs] open FAIL '/dev_flash/sys/external/flashMP3.pic'`. MultiStream loads the **firmware MP3 decoder
  plugin** from dev_flash at run time. The runtime serves /dev_flash only when **`PS3_DEV_FLASH`** points at a real firmware
  tree. Run with `PS3_DEV_FLASH=$HOME/.config/rpcs3/dev_flash` (the user's own FW 4.93 from RPCS3; never copy or commit it).
- With it (boot 56): the file opens, no synthesised stop, and the call now lands in the loaded plugin at LS 0x20C20 (unlifted).
  With `SPU_INTERP_UNLIFTED=1` as well (boot 57): **the MultiStream update thread no longer blocks** (0 BLOCKED on 0x0140F000,
  was 24), the audio task keeps running (~8.2k signals, 77 waits in 90 s), and the log grows to 19.7k lines.
- Also seen: the extracted `USRDIR/audio/` is empty, so opens of `audio/dspsettings/*.mng` and `audio/atvsmall_player.vsb`
  fail. They may be served from ms2.psarc via FIOS or genuinely missing from the extraction; not investigated yet.
- **Still:** Bink reads only the 256 KB header; no flip.
- **Next:** (1) lift flashMP3.pic relocatably like the DSP modules (it's an SPU ELF; firmware-derived, so its lift goes to
  `fw_private/`, never committed) so the interpreter isn't needed; (2) sample the main thread and the Bink threads again to find
  the next wait; (3) check the missing audio/*.mng/.vsb files (7z extraction vs psarc).
- **Run line now:** `PS3_DEV_FLASH=$HOME/.config/rpcs3/dev_flash SPU_INTERP_UNLIFTED=1 PS3_VFS_ROOT=$PWD/disc PS3RECOMP_VK_GUEST_PROGRAMS=1 port/build/MyGameRecomp $PWD/game/EBOOT.ELF`

### Session: after MultiStream runs: what holds the first frame
- The ISO's `PS3_GAME/USRDIR/audio` directory is **empty on the disc itself** (`7z l`), so the extraction is fine. The failed
  opens of `audio/dspsettings/*.mng` / `audio/atvsmall_player.vsb` under /dev_bdvd are the game probing the disc. The
  files presumably come from ms2.psarc (FIOS). Not a blocker as far as seen.
- Boot 58 thread snapshot (60 s, run line with PS3_DEV_FLASH + SPU_INTERP_UNLIFTED):
  - main thread: `00435EB0 < 005346A8 < 00018518 < 00780170 < 00082358`, inside `sys_time_get_system_time`. The host
    frame `ppu_gcm_pump` is just the FIFO pump every `ps3_hle_call` runs, not a GPU wait. **Same time-polling loop as before.**
  - binkspu (SPU thread) is actively executing (not waiting). The Bink IO (tid 28) and Bink Audio (tid 27) threads were inside
    `sys_mutex_lock` (guest 00C71238 / 00C6AA78) at the snapshot; earlier MUTEX_WATCH found no wait > 5 s. Recheck with
    MUTEX_WATCH now that audio runs.
  - The MultiStream update thread sleeps normally (clock_nanosleep), the audio task waits for its next signal: healthy.
  - Both `AsyncRenderThread`s (tid 14, 25; entry 0x01088970) exit deliberately with status 0xBABE: short-lived workers, not crashes.
- **Next:** what does the main loop at func_005346A8 wait for? Sample `ctx->gpr` and the memory it reads (as was done for the
  glyph packer: `-DPORT_DEBUG_TUS=<chunk of 005346A8>`, line numbers, then the polled addresses). Also: is the Bink IO thread
  reading at all (fd reads after the header) and is any GCM command/flip issued (DIAGNOSTICS: FLIP_DBG / GCM_* switches)?
- **Main loop (boot 59, chunk 005 built with -g via `-DPORT_DEBUG_TUS=ppu_recomp_005.cpp`):** func_005346A8 spends its time at
  lines 350620/350630 (`sys_time_get_system_time` + func_00757768, a time-difference helper). The surrounding block
  (from loc_00534FB8) loops back to loc_00534720 unless **the byte at `[[r25] + 0x91]` is non-zero**, followed by a check
  for a status value 0xB. **Next:** read r25 live (the sample script records ctx->gpr), find what object `[r25]` is, watch
  that byte with `PPU_WWATCH=<ea+0x91> PPU_WWATCH_LEN=1` and find which subsystem should set it (loading / Bink / audio).
- **What the main loop waits for:** r25 = 0x106B267C in every sample, and `[0x106B267C]` is **NULL** after 55 s (so the
  flag read at +0x91 hits address ~0x91 = 0 and the loop goes round again). `PPU_WWATCH=0x106B267C` (line granularity):
  one-time init by guest fn 0x00532130 (lr 0x00532184) of a structure at **0x106B2670**: +0x0/+0x4/+0x8 = self/list-head
  pointers, +0x18/+0x19 = 1. **+0xC (0x106B267C) is never written.** The main loop is waiting for something to be
  queued/registered in this structure (current job/state/screen?) and nothing ever does.
- **Next:** find the writers of that structure's +0xC: statically, search the lifted PPU code for functions that call
  fn 0x00532130's siblings or store to `<obj>+0xC` of this type (start from 0x00532130's callers and the code around the
  main loop's call chain 005346A8 < 00018518 < 00780170), and at run time check which thread should insert (likely a loader/
  resource or the state machine). Compare with what the 106b21d0/106b25c0/16f27fb0 worker threads (guest 006F3B48 <
  009B3528 < 006F4C60, waiting in pthread_cond_wait) are waiting for: they may be the producers, parked on a missing event.

### Session: firmware MP3 plugin lifted (patch 0012); no interpreter needed
- **Load pattern (helper, from flashMP3.pic + the task's loader at LS 0x76C0, called from 0x7E98):** the task GETs a small
  load header from the code-slot EA (state block +0x1C) into LS 0x19800 (image EA, first vaddr 0x80, size ~0x10360, entry
  vaddr 0x74A0 = `decodeFrame`), stores `0x19800 + (entry - first)` into the call slot LS 0x3BBB0 (= 0x20C20), then streams
  the plugin into LS 0x19800 **in pieces of at most 16 KB** from consecutive EAs.
- **Toolkit (patch 0012):** embedded relocatable modules may now arrive over several GETs (a pending candidate per context,
  confirmed when the whole span matches; dropped when other bytes land). Test extended (synthetic bytes only); suite 196/196.
- **Port:** `tools/lift_flashmp3.py` lifts `.text` (19 functions, 0 unsupported, canon 0x20090, prefix fmp3_, image id
  0x464D3301) from the user's own firmware into the gitignored `fw_private/flashmp3/`; `port/CMakeLists.txt` compiles it
  when present (FLASHMP3_DIR). Regenerate: `python tools/lift_flashmp3.py` (defaults to the RPCS3 dev_flash path).
- **Boot 62 without SPU_INTERP_UNLIFTED:** 0 unlifted branches, 0 synthesised stops, no "no free resident code span";
  MultiStream healthy (0 BLOCKED, ~8.2k signals, 74 waits). **The interpreter fallback is no longer needed.**
- **Run line now:** `PS3_DEV_FLASH=$HOME/.config/rpcs3/dev_flash PS3_VFS_ROOT=$PWD/disc PS3RECOMP_VK_GUEST_PROGRAMS=1 port/build/MyGameRecomp $PWD/game/EBOOT.ELF`
- Still open: the main loop waits for the list at 0x106B2670 (+0xC never set), see above; no frame yet.

### Loop round 1: who should fill 0x106B2670+0xC
- The object at 0x106B2670 is created once at boot: constructor **func_00532130** (`this` = r3 = 0x106B2670), reached
  indirectly (no direct callers in the lift) from **func_00047098 < func_00061988 < func_00013CD8** (startup path). It
  allocates via func_007568C8 and stores itself into an owner's field +4; it sets +0x0/+0x4/+0x8 and +0x18, not +0xC.
- **Hardware watchpoint** (gdb `watch -l` on host `vm_base+0x106B267C`, armed right after the constructor): **no write at all in
  60 s**, from game code, runtime or DMA.
- The class's methods sit together around 0x00530000–0x00538000 (constructor 0x532130, main loop 0x5346A8, the `+0x91` flag
  writers 0x536A2C..0x536C68). Functions in that range that store to some `+0xC`: 0x530C8C/C98, 0x530F0C/F10, 0x5318F4/F8,
  0x53212C/30, 0x532F94/98, 0x5339C0/C8, **0x5346A8 itself (3 sites)**, 0x536CF4/F8, 0x536F5C, 0x537000/10/30, 0x5370C4/D0,
  0x537948, 0x5379C0, 0x537A54/58. (Pairs like 0x530C8C/0x530C98 are two entries into the same body.)
- The main loop writes small records (+0x0..+0x14, `+0xC` from a register) at loc_005349A8, so it manages several records
  of this kind; whether it is also the consumer of the list is not established yet.
- **Next (round 2):** set gdb breakpoints on the candidate setters above (all at once; log which ever fire, with `this`) and on the
  `+0x91` writers; whichever never fires but should is the gap. Read the main loop between loc_00534720 and loc_00534FB8 to
  learn what it does when `[obj+0xC]` is NULL (does it wait for a producer, or should it create the first entry itself and
  is skipping that because of a state/flag read elsewhere?).

### Loop round 2: which candidate setters run
- gdb breakpoints (non-stopping, 60 s) on all candidate `+0xC` setters and `+0x91` writers in 0x530000–0x538000. They run on
  **this = 0x106B2650**, the owning object (0x106B2670 = 0x106B2650 + 0x20; **the polled slot is 0x106B2650 + 0x2C**):
  0x530C98 ×51, **0x530F10 ×926**, **0x532F98 ×521**, the flag writers 0x536AB8 ×28 and 0x536C68 ×23. Other objects:
  0x536F5C ×29 (0x106B5BA0/…), 0x537A58 ×27, 0x5379C0 ×1, 0x5339C8 ×3 (stack objects). Never called: 0x530C8C, 0x530F0C,
  0x5318F4/F8, 0x53212C, 0x532F94, 0x5339C0, 0x536CF4/F8, 0x537010/30, 0x5370C4/D0, 0x537948, 0x537A54, 0x536A2C/30,
  0x536AB4, 0x536C5C. (Pairs like 0x530F0C/0x530F10 are two entries into one body, so "never" on one half is meaningless.)
- **False lead ruled out:** func_00537000 ran once with r3 = 0. It's called from **func_003BBC80 = the global-constructor
  runner** (walks the .ctors table backwards from TOC+0x5DE0 until -1, calling each entry with no arguments), reached from
  `.init` (func_00010200). r3 is just leftover there; 0x537000 is a global constructor. Logging `this = r3` only means
  something for real member calls.
- So the object 0x106B2650 is active (hundreds of method calls) but its field +0x2C is never set.
- **Next (round 3):** (1) read what 0x530F10 / 0x532F98 / 0x530C98 do with `this` (they write some +0xC: of which
  sub-object?), and the main loop between loc_00534720 and loc_00534FB8 for what it does while `[0x106B2650+0x2C]` is NULL;
  (2) identify what kind of entry belongs in +0x2C (an object with a byte flag at +0x91 and a status compared with 0xB), e.g.
  find code that reads `+0x91` and compares a field with 0xB elsewhere, to learn the class and its creator.

### Loop round 3: CORRECTION, the main loop is not stuck on a NULL slot
- A counting breakpoint at the start of loc_00534720 (ppu_recomp_005.cpp:350013, the block that dereferences the slot) shows
  **r25 = 0x106B265C and [r25] = 0x106B26A0 (valid), 326,136 passes in 60 s**. The r25 = 0x106B267C used in rounds 1–2 came
  from samples at *other* lines of this 2,400-line function, where r25 holds something else (it is reassigned several times:
  `r19+0xC`, `[r28]`, `[r19]`, `r10+4`, …). **So "the main loop waits for 0x106B2650+0x2C / 0x106B267C to be set" was wrong:**
  that field is simply unused in this phase. The candidate-setter and hardware-watch results stand as facts but no longer
  matter.
- Lesson: only trust a register value for the program point where it was sampled. Use line-level breakpoints like this one.
- **What is true:** the main loop is a busy state machine (~5,400 passes/s through this block, with the system-time poll and
  func_00757768 in between) running on the object at 0x106B26A0 (fields +0x17C..+0x194 used: +0x194 vtable-like, +0x180/+0x184
  a pointer range iterated in 4-byte steps, each entry's object checked at +0x18).
- **Next (round 4):** find which state it is in and what its exit condition is. Break at the loop's back-edges / exits and the
  branch at the end of the iterated range (loc_0053479C → 0x535088 exit), and log the values that decide them (the entries'
  +0x18 words, the +0x17C list, the byte flags). Find which subsystem's state those values come from (loading, Bink, rendering)
  and why they never change.

### Loop round 4: FIRST FRAME CONFIRMED (milestone)
- `GCM_CTXDBG=1 GCM_FLIPCOUNT=1 FLIP_DBG=1 GCM_DRAINDBG=1`: the game issues GCM commands, the runtime drains the FIFO
  (~300 completed drains), **20 SetFlipCommand calls and 776 presented flips in 60 s**. Earlier boots only *looked* flip-less
  because flips are logged only with these switches.
- `PS3RECOMP_VK_DUMP=<dir>/frame.ppm PS3RECOMP_VK_DUMP_EVERY=60`: the last presented frame (1280x720) is a **fully decoded
  intro-video frame** (coastal cliffs and jungle with ships at sea; 5,177 distinct colours in a sample). The Bink intro plays.
  Image kept locally only: `work/runs/frames_boot67/frame.{ppm,png}` (game-derived, never commit).
- Consequences: "Bink reads only the header" was a measurement artefact (the video data reaches the decoder via a path the
  `[fs] read fd=` count didn't cover), and the main loop at func_005346A8 is the normal running frame loop, not a stall.
- **Run line:** `PS3_DEV_FLASH=$HOME/.config/rpcs3/dev_flash PS3_VFS_ROOT=$PWD/disc PS3RECOMP_VK_GUEST_PROGRAMS=1 port/build/MyGameRecomp $PWD/game/EBOOT.ELF`
- Loop stopped here per its protocol (first frame presented); the user decides the next milestone (e.g. intro → menu,
  input, audio output, performance).

### Handoff: menu investigation blocked by unavailable Vulkan device
- Both repositories were clean before the handoff. The user selected the main menu and menu input as the next milestone.
- This execution environment exposes neither `/dev/dri` nor `/dev/kfd`; `vulkaninfo --summary` reported
  `vkEnumeratePhysicalDevices failed with ERROR_INITIALIZATION_FAILED`. The only visible Vulkan ICD manifest was Radeon.
- A separate bounded boot, `runs/handoff-probe-MDrq0vrm/boot.log`, reached guest startup but recorded
  `vkEnumeratePhysicalDevices failed (VkResult -3)` and `Vulkan backend init FAILED` (lines 59–60). No frame dump was
  produced. The run was forcibly stopped by the 20-second timeout (exit 137 after the kill grace period), not diagnosed
  as a guest crash. It did not establish what happens after the intro or whether menu input works.
- The saved boot 67 log identified an RX 7900 XTX and a second AMD GPU; those devices are not visible in the current
  execution environment. Restore GPU access or run on the host to continue; do not interpret the unavailable device as
  a game or Vulkan backend defect. The intro file reports a duration of approximately 105.4 seconds via ffprobe.
- The runtime documents keyboard fallback when its window has focus: arrows for d-pad, Z for Cross, and Enter for Start
  (`ps3recomp/libs/input/cellPad.c`). `PAD_FILE` also supports controlled input.

### Handoff: Wayland window recovered, input and menu unverified
- The user ran the port on the host GPU. The initial run omitted `PS3RECOMP_VK_WINDOW=1`, so it was headless despite
  the misleading generic `window open` log. With the switch, `runs/menu-window-0zqdLIxI/boot.log:59–65` showed
  Wayland and `vkGetPhysicalDeviceSurfaceFormatsKHR` returning VkResult 5 (`VK_INCOMPLETE`), after which the
  swapchain was disabled. The backend limited the queried list to 64 entries and rejected incomplete results.
- Toolkit change: enumerate the complete format list dynamically and retry a changing list, with a bounded retry and
  explicit allocation/error handling. Synthetic `test_vk_surface_formats` checks >64 entries, preference beyond index
  64, a changing list, empty/error responses and bounded repeated incompleteness; it passes. Port rebuilt successfully.
- Host retest `runs/menu-fixed-llIONIhK/boot.log:59–70` created a Wayland swapchain; user confirms the window opens
  and intro plays. Captured `runs/menu-fixed-llIONIhK/observation.png` shows an avatar and interface icons but no legible
  text. Its identity as the main menu is not established. User reported that controls did not change an earlier screen.
- That log line 11346 says keyboard fallback active; the code logs it only after a mapped key is detected while focused.
  It does not say which key, whether the guest received a usable button edge, or whether the screen reacted. The user
  reported trying Z, Enter and WASD while focused; WASD is not the d-pad mapping. In host run
  `runs/menu-fixed-Tbb1DdQM`, the user reports that arrow keys change the character and zoom in/out, while Z does not
  advance. The user subsequently reported A changes sex, X does nothing, and Y opens a menu without text; they confirmed
  Y is the accept key. The Linux fallback reads physical SDL scancodes: on a German QWERTZ keyboard the physical key SDL
  names Z is labelled Y, consistent with that observation. This
  verifies visible directional and A-key responses; the textless menu's identity is unknown. The saved
  `observation-character.png` shows a different character than the previous capture. In `menu-fixed-3k2Mgfwo`, the
  user described Y opening a black overlay with selectable but unreadable entries; `observation-overlay.png` confirms
  a dark overlay without legible text. The user navigated the textless selections and reported entering a race but could
  not finish it because of graphics bugs. `menu-fixed-3k2Mgfwo/observation-race.png` is almost entirely white, with some
  visible UI shapes. The main menu identity, missing-text cause and white-frame cause are not yet established.
- Independently, the synthetic SDL keyboard test `libs/input/tests/test_pad_keyboard.c` passed, including arrows, Z and
  Enter through guest report serialization. `python3 tools/test_pad_file_reports.py` also passed all seven cases. These
  fixtures do not by themselves prove that a real menu reacts to input; the subsequent host run supplied that evidence.
- Toolkit patch `patches/ps3recomp-0013-vulkan-surface-formats.patch` contains the verified window fix and synthetic
  regression test, and applies against `ps3recomp` at `b477e8bd`. Font trace diagnostics remain local and are not part of
  that patch. The missing menu text and washed-out race frame remain to be investigated.
- The user confirmed Y skips the intro. A local real-TTF rasterizer fixture produced 84 nonzero pixels for 'A'. In host
  run `runs/font-host-KFCmxUDH/boot.log`, all first 40 traced render calls had a null surface buffer and wrote no pixels,
  while metrics were nonzero for most characters.

### MISSING MENU TEXT: root cause and fix (cellFont NULL surface buffer)
- Bounded `PS3_FONT_RENDER_TRACE` instrumentation in `libs/font/cellFont.c` (temporary, not part of any patch) showed
  that in host run `runs/font-menu-fVbrkkAl/boot.log` **all 166** `cellFontRenderCharGlyphImage` calls reached the menu
  with `buffer=null`, so no glyph pixels were ever produced.
- Cause, from the lifted call site `port/recompiled/ppu_recomp_006.cpp:112912–113049` (same pattern at 113742–113879):
  the title calls `cellFontRenderSurfaceInit(surf, r4 = 0, pitch, 1, w, h)` with a **NULL buffer**, then calls
  `cellFontRenderCharGlyphImage` and copies the glyph rows out of `CellFontImageTransInfo.Image` (`[sp+0x84]`) into its
  own glyph atlas via `func_00756518` (memcpy), using `imageWidthByte`/`imageWidth`/`imageHeight` from `[sp+0x88/8C/90]`.
  The HLE only rasterised when `surface->buffer != NULL` and otherwise stored `Image = 0`, so every row memcpy read
  guest address 0 and the atlas stayed blank — consistent with the icons and layout drawing while all text was absent.
- Fix (`patches/ps3recomp-0014-cellfont-null-surface-glyphs.patch`): when the caller's surface has no buffer, rasterise
  the glyph into a zeroed scratch block in the HLE heap window (`FONT_SCRATCH_EA = FONT_LIBRARY_EA - 256 KB`, below the
  font-library word) and return it as `Image`/`Surface` with a tight `imageWidthByte = width * pixelSizeByte`. The
  in-buffer blit path and the no-rasteriser fallback are unchanged; an oversized bitmap still falls back rather than
  overflowing. Size arithmetic is 64-bit and bounded by `FONT_SCRATCH_SIZE`.
- Test: `libs/font/tests/test_font_hle_args.c` gained a NULL-surface case driven by an embedded 344-byte synthetic
  TrueType font (no game or system font data): `Image`/`Surface` must be the scratch EA, the pitch must equal the bitmap
  width, and the rasterised glyph must contain nonzero pixels. `python3 tools/test_font_hle_args.py` passes.
- Verified on the host GPU in `runs/font-fixed-V0MQT2uS`: the user reports menu text is present and navigation works;
  `observation.png` shows the controls screen with fully legible German labels ("Bewegungssensor", "Bremsen/rückwärts",
  "Nach rechts/links lenken", "Kamera Ändern", "Hupe/Spott", "LADEVORGANG"). The user notes the text looks slightly washed
  out, possibly a resolution scaling artefact — not investigated.

### Race rendering investigation: pass capture, feedback draw drops
- Host capture `runs/race-pass-jf6k4G7N/passes/passes.txt` begins after a frame of 1040 guest draws and records
  12 passes. In pass 004, colour target A at 0x00750000 is already strongly white at pass close: sampling every
  eighth pixel gives 78.2% near-white in its left 1280x720 half, 64.0% in the right. Target B is not similarly
  saturated. Pass 004 has 204 recorded draws and no recorded clear; its initial contents were not captured, so
  this does not prove which draw or preceding pass made it white. Pass 003 targets a different surface.
- Target A from pass 004 and pass 008 is byte-identical, while passes 009 and 010 alter approximately 0.11% and
  0.60% of its pixels respectively. The observed white scene therefore predates those later pass-close captures;
  do not infer that pass 004 created the white background without a pre-pass image.
- The same run's `boot.log:30725-31158` reports repeated rejected own-target feedback: texture 2556x719, target
  2560x720, matching pitch 10240. `rsx_draw_engine.c` requires equal dimensions; on rejection
  `sink_bind_textures` returns `ENG_INVALID`, causing `sink_end` to skip the entire draw. These are real dropped
  draws, but their contribution to the white frame is not proven. They do not appear in `draws.txt`, because
  `pd_note` runs only after successful texture binding. Do not relax the dimension check blindly: normalized
  coordinates, pitch, crop and sampler behavior must be preserved.
- Next: capture the target before pass 004 and correlate rejected draws with frame, render target and shader hash,
  including rejected events in pass diagnostics or via a bounded opt-in trace. Then isolate the earliest bad write

### Race rendering: diagnostics added, wash-out localised to the scene pass
- **New opt-in diagnostics** in `libs/video/rsx_draw_engine.c`, off by default, no behaviour change:
  `RSX_ENGINE_PASS_DUMP_BEFORE=1` snapshots each colour target as `<dir>/beforeNNN_tK.ppm` at pass start; rejected
  texture bindings are logged to `draws.txt` as `drop texture-bind frame … open-pass … targets …` (they were invisible
  before, because `pd_note` runs only after a successful bind); `RSX_ENGINE_FP_CONST_DUMP=<file>` writes the fragment
  constant block that the first draw of each new pipeline runs with. Regression coverage added to
  `libs/video/tests/test_color_feedback_engine.c` (pre-draw snapshot exists when enabled and is absent by default; a
  rejection is logged and emits no draw); 53 checks pass and `tools/test_rsx_immediate_vertices.py` stays green.
- **Pre-pass capture** (`runs/race-before-azNBmSTj`): target A 0x00750000 is already 71.8% near-white *before* pass
  004's first draw; after its 204 draws it is 78.7%. The wash therefore predates the G-buffer pass and is inherited
  from earlier frames — A is never cleared in any captured pass, so it keeps the previous frame's saturated content.
- **Extended capture** (`runs/race-extended-mqNxYQag`, 80 passes over two frames, 1013 guest draws per frame) maps the
  whole chain. Notable: 0x00ED0000 and 0x01650000 are 100% black at pass close (0x00ED0000 doubles as the zeta and its
  colour writes are masked off in the depth prepass, pass 001/034/066); the bloom pyramid down/up chain (passes
  011–016, 019–021, 043–048, 051–053) feeds the composite; pass 032 and pass 064 (the 1280x720 display surface
  0x00010000) both come out blown out.
- **Quantified**: the composite is largely independent of scene brightness. Binning scene (pass 022) against composite
  (pass 032) brightness: where the scene is dark, the composite is mid/bright in 50.7%/45.9% of samples; where the scene
  is bright, 60.7% bright and 27.9% white. This is consistent with several explanations, including post-processing;
  it does not establish an additive layer or prove causality. No reference frame or verified pixel-to-pixel coordinate
  correspondence was used. An earlier presented frame was 83% pure white, but it came from another run and cannot be
  directly compared with the pass captures as proof about the present path.
- **Shader dump** (`runs/race-shaders-ARoR2LEo`, `RSX_ENGINE_SHADER_DUMP`): the scene pipeline (pipe 49, fp 9e82d74a…,
  ctrl 0x04008400) ends in `_rsx_srgb_output(...)` on all three targets, and the decompiler's rule
  (`rsx_fp_srgb_output_enabled`: nonzero SET_SHADER_PACKER 0x1FEC, half exports, non-float target) is the toolkit's
  current interpretation; it has not been independently verified against hardware. Double gamma and bad shader inputs
  are hypotheses, not established causes. The shader tail uses fp_constants[16..20] for its final scaling.
- Next: read `fp_constants.txt` from the const-dump run, compare the constants the scene/glow/composite pipelines
  receive against plausible exposure values, and check whether a slot the title never wrote holds stale data. Keep the
  sRGB path under suspicion as the alternative (double encode), but change it only with evidence. Preserve the
  user-supplied run artifacts locally.

### Race rendering: constant dump, and why shader/pass pairing needs one run
- **CORRECTION: `runs/race-consts-MOfyuCMG/fp_constants.txt` is unreliable after slot 0.** The temporary diagnostic
  used `g.fp_constants.values + k * 16u`, but `values` is an array of four-word rows; that advances by 16 rows per
  slot and can read beyond the array. The previous statements that later slots were zero and that exposure constants
  were sane are withdrawn. The production copy to the shader constant buffer is separate and was not changed by this
  diagnostic bug. `rsx_fp_collect_constants` reads inline constants from the current ucode; game code may patch the
  program, so a dump taken at pipeline creation does not establish the values for every later draw.
- **Trap worth remembering:** pipeline numbers are assigned per process and are **not stable across runs**. In the
  const run pass 022 uses pipe 97 and pass 032 pipe 86; in the earlier shader run the same passes used different
  numbers, so pairing a `pipeN.ps.hlsl` from one run with `pipeN` from another run is invalid. Any shader↔pass
  conclusion has to come from a run that dumps passes **and** shaders together.
- The captured scene target is saturated and the final composite is also washed out. The relative contribution of the
  scene, post-processing, sRGB handling and present path remains unproven. `RSX_ENGINE_SKIP_FP=<fp hash>` can disable
  a program experimentally, but may affect multiple passes or reuse stale targets; interpret comparisons accordingly.
- Recovered the captured pipeline-creation bytecode constants directly from the same-run `race-shaders-ARoR2LEo`
  `.fp.bin` snapshots using the decompiler's halfword-swap/inline-slot scheme. For pipe 49, slots 5 and 20 contain
  approximately `(4.5, 4.24, 3.95, 0)` and `(0.0625, 0, 0, 0)`. These replace the invalid diagnostic values, but
  may differ from constants on later draws. Fixed the diagnostic to read `values[k]` using `memcpy`, with a synthetic
  two-slot regression test (`test_color_feedback_engine.c`, 55 checks passed); the platform-neutral draw-engine
  regression also passed and the port rebuilt.
- **Blur isolation:** host run `runs/race-skipblur-9cPLBwhX` set `RSX_ENGINE_SKIP_FP=4bd595e83189f36e`, the hash of
  a blur pipeline in the earlier same-run pass/shader capture. The matching program was created in this run (boot log
  line 1786); the captured `frame.png` still shows a severely overexposed race. This is evidence that disabling that
  hash alone does not restore the image, not proof that all bloom is irrelevant: the runs have different frame/camera
  state and the skip can affect other uses of that shader. The cause is still unknown.
- **sRGB output isolation:** added the local opt-in diagnostic `RSX_ENGINE_NO_SRGB_OUTPUT=1`, which bypasses shader
  output conversion without changing the default path. `test_rsx_framebuffer_srgb.c` confirms the override selects the
  unconverted pipeline and removing it restores the converted pipeline; the synthetic test and port rebuild passed.
  Host run `runs/race-no-srgb-sl8jeDOI/frame.png` remains severely white. This does not prove sRGB never contributes:
  the captures differ in frame/scene state and the diagnostic changes every eligible shader, not just one pass.

## Same-run frame chain capture and the sub-rectangle feedback test (2026-11-28, no host run yet)

**Tooling only. No new game evidence yet; the cause of the white race frame is still unknown.**

- **`RSX_ENGINE_FRAME_CHAIN=<existing dir>`** (local toolkit edit in `libs/video/rsx_draw_engine.c`, diagnostic only,
  off by default, does not change rendering). It captures **one** frame from its first command to its present, inside
  one process. Which frame: touch `<dir>/capture` while the scene is on screen (it is removed when the capture
  starts), or `RSX_ENGINE_FRAME_CHAIN_AT=<present counter>`, or `RSX_ENGINE_FRAME_CHAIN_MINDRAWS=<n>` (plus
  optional `_SKIP=<k>`). Outputs:
  - `chain.txt`: every command in order. Each draw has pipeline, FP hash, targets (format/size/pitch/AA/serial),
    zeta, colour masks, blend factors/equations/constant colour, depth/alpha/stencil/cull, scissor, viewport, each
    bound texture with where it resolved (own target copy, another surface with serial, depth, guest memory) and
    the **exact fragment constant buffer uploaded for that draw**. Also logged: clears, guest transfers into
    targets, surfaces created mid-frame, and every **SKIP** with its reason (`texture-bind-rejected` with the
    texture's size/pitch, `empty-scissor`, `no-pipeline`, `vertex-fetch-failed`, …).
  - `stats.tsv`: after every draw/clear/transfer, for each target it touched: unclamped mean RGB, min, max,
    near-white fraction (R,G,B ≥ 0.95), over-1.0 fraction (FP16 targets), NaN/Inf count, centre pixel. Also rows for
    frame start, pass before/end, inputs and present.
  - `summary.txt`: the first jump (≥ 0.05) of near-white or over-1.0 per surface, and the first time each surface
    exceeds 50 % near white, with draw/command/pass numbers.
  - Images: `start_sNN.ppm` (every surface at frame start), `pPPP_before/end_tK.ppm` (full), `dDDDD_tK.ppm` after
    every draw on a fixed grid (every `RSX_ENGINE_FRAME_CHAIN_STEP`=4 px from (0,0); `_IMAGES=0` disables),
    `input_sNN_wSERIAL.ppm` / `input_zNN_wSERIAL.pgm` for each sampled surface version, `present.ppm`.
  - The Vulkan present is a plain UNORM→UNORM blit of the presented surface (`vk_eng_present`), so `present.ppm`
    is what the window shows, apart from scaling.
  - Synthetic regression `libs/video/tests/test_frame_chain_engine.c` (**29 checks passed**): a modelled backend
    (each surface one colour; each draw adds 0.3) runs a two-pass frame with a clear, additive ONE/ONE blend, an
    empty-scissor skip, a rejected crop read and a texture read of the first pass's target. It checks capture of
    only the selected frame, command order, measured values (0.2 → 0.502 → 0.8 → 1.0), the summary's jump at
    draw 2, the input record, image sizes and pixels, the trigger file, and that it is off without the variable.
- **Sub-rectangle feedback (`PS3RECOMP_ENG_FEEDBACK_SUBRECT=1`, opt-in, off by default; changes rendering when on).**
  `eng_color_feedback_subrect` accepts an own-target read that starts at the target's base with the target's own
  non-zero pitch, the same format/linear/2D/no-mip layout, and width/height ≤ the target. That is the captured
  2556×719 read of a 2560×720 FP16 target. Texel (x,y) is then target pixel (x,y), so the engine samples a
  **cropped copy** of the top-left w×h region (new optional backend hook `color_snapshot_rect`, implemented in
  `rsx_vulkan_backend.c` by generalising the existing colour copy). Normalised coordinates and edge clamping then
  span 2556×719, not the whole target. Rejected as before: different/zero pitch, larger dims, format
  reinterpretation, swizzled, mipmapped, a backend without the hook, two different crops of one target in one draw.
  A texture starting **inside** a target (not at its base) is still not detected as feedback and uploads from
  memory as before. Regression `libs/video/tests/test_color_feedback_subrect.c` (**32 checks passed**; three
  deliberate engine mutations were each caught). Whether this changes the white race image is **unknown** until a
  frame-chain capture shows it.
- Existing tests after both changes: `test_color_feedback_engine.c` 59/59, `test_rsx_draw_engine.c` 263 + `single` 5
  (also with `PS3RECOMP_ENG_FEEDBACK_PER_PASS=1`), `test_rsx_framebuffer_srgb.c` 0 failures,
  `tools/test_rsx_immediate_vertices.py` passed. The port rebuilt (`port/build/MyGameRecomp`, 22:08) with only the
  existing warnings. Both new tests were added to the toolkit's `.github/workflows/linux.yml` (local, unpushed).
- **First frame-chain host runs.** `runs/race-chain-aeAiyzFR` captured nothing: the trigger was never created
  (`$out` exists only in the terminal that set it; the instructions were wrong). `runs/race-chain-tfeInbhL`
  (`MINDRAWS=800 SKIP=300`) captured "frame" 6013, but **presents are not guest frames** in this setup. The
  previous present interval held 3000 guest draws, while the captured interval held only 400 draws: the 1024×2048
  shadow pass into `0x0B030000` with three scissored clears, and no skips. It ended at a host present of the stale
  display buffer. The host frame clock presents independently of the guest's flips, roughly once every three guest
  frames here.
- **Same-instant observations** from that run's frame-start snapshots (`start_sNN.ppm`, `stats.tsv`), all read
  at one moment in one process:
  - Scene target `0x00750000` (RGBA8, 2560×720, AA 2×1) is 84 % near white. Its image shows the quad bike and
    scenery under a white wash, so the white is already present in the scene target itself.
  - Display buffers `0x00010000`/`0x00394000` are 85 % near white.
  - The FP16 downsample chain holds very large values: `0x02195900` 320×180 mean ≈ 12.3, max 16, 96 % of pixels
    over 1.0; `0x022BCE00`…`0x022C1600` (40×22 … 10×5) means ≈ 12, max 16; `0x02276900`, `0x022AED00`,
    `0x02206100`, … means ≈ 5.4, max 8.
  - `0x02903600` (FP16 16×16) is uniformly (3, 0, 0, 0.1), and `0x07EBA600` (FP16 16×16) has centre
    (0.68, 0.56, 0.02, 0.09). Their roles are unknown.
  - Hypothesis only, not tested: the round maxima (8 and 16) look like a fixed scale applied to an 8-bit
    source, for example an RGBA8 target carrying an encoded HDR range. Alpha statistics were not recorded in that
    run, so it is open whether the scene target's alpha is what the game expects.
- **Fix to the capture:** frame boundaries are now **guest flips**: the in-FIFO flip word through
  `rsx_draw_engine_note_flip`, the FIFO flip method `sink_flip`, or `present_buffer`. `note_flip` only posts the
  flip, and the engine takes it at its next command or present, so no readback runs on the GCM caller's thread.
  Host presents inside a captured frame are logged ("host present N … the frame continues") but do not end it.
  A title that never flips falls back to presents. `_MINDRAWS` now counts guest draws per flip; `_AT` counts frame
  boundaries. `stats.tsv` gained `mean_a` and `alpha_one` (fraction of alpha ≥ 1) before `image`. The test grew to
  **32 checks** (host present mid-frame, posted flip taken at the next command, flip ends the frame). All other suites
  re-run and pass; the port was rebuilt at 22:34.
- **Frame boundaries, measured (`runs/race-chain-fliplog-MeX5C2Vs`, `RSX_ENGINE_FRAME_CHAIN_FLIPLOG=1`):** all race
  flips are noted from one non-walker thread (the title's PPU path through `gcm_flip_request`), not from the thread
  that submits draws. Normally ~5800 guest draws lie between flips, but while a capture slows the walker the next
  flip arrives after ~300 draws, so flips are **not in command order**. The capture therefore spans by draw count:
  `RSX_ENGINE_FRAME_CHAIN_DRAWS=<n>` (flips inside are logged as markers). Test grew to 38 checks.
- **Automated headless capture:** `work/tools/race_capture.sh <label> [VAR=value …]` (local, untracked) boots
  without a window, drives the menus with `PAD_FILE` (intro skip → Zeitfahren → Freies Spiel → defaults → motorbike),
  saves `steps/*.ppm` before each press, and captures 6500 draws at race size (`MINDRAWS=800 SKIP=150`, `STEP=8`).
  The host GPU is now usable from the agent session.
- **Baseline `runs/race-chain-baseline-iDebP8by` (6501 draws, 872 MB):** passes per frame are shadow
  `0x0A820000` (~2340 draws, captured slowly) → `0x00ED0000` → `0x01650000` → `0x07B85500` 640×480 → **scene MRT
  A=`0x00750000` + B=`0x01650000`** (pass 4, ~540 draws) → next frame. Observations:
  - The scene target enters pass 4 already **76 % near white with alpha 1.0 everywhere** (`p004_before_t0.ppm`).
    Pass 4 has no clear, and its draws barely change the statistics (0.7597 → 0.7598 over the first 40 draws).
  - `0x07B85500` reaches 97 % near white in pass 3 (draw 2492).
  - The summary's first jump on the scene target is at draw 2701 (0.758 → 0.850).
  - Hypotheses to test, not established: the bulk white is inherited by the scene target from an earlier write
    (another pass, an aliasing surface, a guest transfer, or the previous frame's post-processing writing back
    into it), rather than produced by the scene draws.
- **Capture perturbation found and fixed (loop iteration 1).** Every per-draw capture so far triggered exactly one
  `FIFO resync (unmapped-JUMP)` shortly after it started (`runs/race-chain-baseline-iDebP8by`,
  `race-chain-fliplog-MeX5C2Vs`, `race-chain-tfeInbhL`: one resync each, always just after "capturing"). The
  readback after every draw slowed the walker until the title's ring overtook it, and whole passes were dropped:
  those captures contain **no post-processing passes**, an artefact of the capture. New
  `RSX_ENGINE_FRAME_CHAIN_PER_DRAW=0` logs every draw in full but reads targets back only at pass boundaries,
  inputs, start and end (test: 42 checks).
- **Light capture `runs/race-chain-light-ADdy0AV8` (no resync, complete frames, ~1263 commands each).** Frame
  order: shadow `0x0A820000` (~1067 draws) → `0x00ED0000` → clear `0x01650000` → `0x07B85500` → **scene MRT
  A=`0x00750000` + B=`0x01650000`** (pass 4, ~62 draws, pipes 142, …) → small passes → A again (passes 8, 9) →
  FP16 bloom chain `0x02195900`…`0x022C1600` (input: B as RGBA8) → B rewritten (pass 16) → … → resolve
  `0x01DD0000` (pass 21: A as RGBA8, B as `Y16_X16_FLOAT` 0xBF) → … → composite into the display buffer (pass 28).
  - Observation: after pass 4, **B looks like a correctly exposed scene and A is washed out**
    (`p004_end_t0.ppm` vs `p004_end_t1.ppm`). The resolve output and the final composite are washed out.
  - Observation: scene shader `fp 6755B42A5DE701FC` (pipe 142, `shaders/pipe142.ps.hlsl`) writes output 0 (A)
    = `h0` and output 1 (B) = `h0 × c[47]`, with `c[47] = 0.0625`. sRGB output conversion applies to both. There
    is no blending, and the masks are full.
  - Observation (pixel test): wherever A is not clipped (172 k pixels), B = sRGB(linear(A)/16), with mean abs
    error 0.003 and a median linear ratio of 0.0625. So the MRT outputs are internally consistent.
  - Inference: since B = sRGB(h0/16) averages 0.79, the lit colour **h0 is ≈ 8 (linear) over most of the
    sunlit scene**. With sun colour `c[31]` = (2.8, 2.6, 2.3), sun direction `c[35]` and specular `c[36]`/`c[38]`
    = 5, a plausible h0 is ~1–2. Some lighting term is several times too large. The washed resolve and bloom
    (bloom chain means ≈ 11.7, max 16 = B decoded ×16) follow from that.
  - Hypotheses for the next iteration, not tested: a wrong decode of a float lookup texture read from **main
    memory** by this shader (`t10` 4×1 `W16Z16Y16X16_FLOAT` 0xBA at `1:0x0077B380`, `t12` 32×512
    `Y16_X16_FLOAT` at `1:0x00414180`, `t11` 256×1 X16 0xB4), the cube-map lighting (`t14`/`t15`, sRGB-decoded,
    mask 7), or a decompiler issue in the lighting arithmetic (the division `h0 /= h3.w`).
- **Loop iteration 2 (2026-11-28/29).** New opt-in diagnostics, all tested and off by default:
  - `RSX_ENGINE_FRAME_CHAIN_GUEST_BYTES` dumps raw guest-memory textures as `guest_*.bin`.
  - `RSX_ENGINE_FP_CONST_OVERRIDE=<fp>:<slot>:x,y,z,w` is a rendering-changing constant override.
  - `RSX_ENGINE_FRAME_CHAIN_PER_DRAW_TARGET=<offset>` (+`_BUDGET`) follows one target draw by draw.
  - `RSX_ENGINE_FRAME_CHAIN_VPCONST=<list>` logs transform constants per draw.

  Tests: frame chain 47, feedback 63, subrect 32, draw engine and sRGB suites pass.
  - **Rejected:**
    - Decode of the scene shader's main-memory lookup textures (`runs/race-chain-guestbytes-7PG0E0gP`). The
      32×512 `Y16X16_FLOAT` table is swizzled, and `rsx_texture_decode` matches an independent Morton decode
      exactly (max diff 0). It is a smooth specular LUT, 0.2–1.07 except 1000 at max gloss and N·H = 1. The 4×1
      `W16Z16Y16X16_FLOAT` table holds small scale/offset values, and the X16 table is a 0→1 ramp.
    - H/R register aliasing in pipe 142: a static scan found no read that depends on it.
    - The result-scale modifier table: it matches RPCS3.
  - **Established:** the resolve pass `fp 6181734F7B54A3D0` outputs A's colour unchanged, and uses `0x01650000`
    read as `Y16X16_FLOAT` only as `alpha = length(xy)` (motion vectors; pass 16 rewrites that target as velocity
    after bloom consumed the scene/16 copy). So **the displayed image is essentially A = h0, clipped**, and
    h0 ≈ 8 is the defect.
  - `runs/race-chain-scenedraws-jaQm8wXH`: in a moving-camera frame, the scene pass is ~2200 draws and B
    brightens gradually over many shaders, not through one draw, so the cause is global.
  - **Lead:** pipe 142's last colour step multiplies by `tc6.y`, which the vertex program sets to
    **`vp_c[33].x`** (a per-draw constant, probably exposure). Next: read its value per draw (capture
    `race-chain-vpconst-*` with `RSX_ENGINE_FRAME_CHAIN_VPCONST=33,35,36,56,57,465`) and check whether it is
    stale, mis-indexed or several times too large.
- **ROOT CAUSE FOUND (loop iteration 3, 2026-11-29).** The white race picture comes from **auto-exposure stuck at
  its maximum**:
  - The scene shaders multiply their final colour by vertex constant **`c[33].x`** (pipe 142: `tc6.y`, used at the
    last colour step). In `runs/race-chain-vpconst-RUz6DVvT` it is **35.3 in every draw of every pass and frame**.
  - Inference, consistent with the test below: the title computes exposure on the CPU from small render targets
    it reads back from local memory. The engine keeps targets on the host GPU, and a CPU load is not trapped, so
    the title read stale memory (no light) and clamped exposure to its maximum.
  - **Opt-in fix `PS3RECOMP_ENG_WRITEBACK_SMALL=<max pixels>`** (`rsx_draw_engine.c` `eng_writeback_small`,
    called from `eng_present`): at every present, each colour surface of at most that many pixels drawn since its
    last store is written into guest memory through the existing `rsx_draw_engine_guest_read` (RGBA8, or FP16 as
    big-endian halves). Test in `test_color_feedback_engine.c`: the FP16 target is stored at present, it is not
    stored again when undrawn, and the option is off by default (**66 checks**). All other suites pass.
  - **Result, `runs/race-chain-writeback-aw5KZGc3` (`=4096`):** `c[33].x` = **0.646** (was 35.3).
    - Display buffers `0x00010000`/`0x00394000`: near white **0.0003 %** (was 68–85 %), mean RGB
      (0.40, 0.37, 0.28).
    - Scene target `0x00750000`: near white 0.004 % (was 76–84 %).
    - `present.ppm` and `last_live.ppm` show a recognisable race: the bike from behind, the field of vehicles,
      sand, sky, the HUD and the "LOS" start prompt. Visual check by the agent; the user has not yet confirmed it on
      screen.
  - **Remaining visible issue (new, not investigated):** the sky, trees and distant background look grainy/speckled.
  - Unknowns: which small target(s) the title actually reads (4096 px covers every target ≤ 64×64; the 16×16 FP16
    targets `0x02903600` and `0x07EC6D80` are candidates); when exactly in the frame it reads them (write-back
    happens at host presents, so exposure may lag a frame); and the performance cost.
  - Proposal, not done: make write-back of small targets the default for this port (for example
    `PS3RECOMP_ENG_WRITEBACK_SMALL=4096` in the launcher, or a narrower rule once the target is known), after the
    user confirms on the host.
- **Grainy sky/background, loop iteration 1 (2026-11-29).** Same-run evidence from `runs/race-chain-verify-IfVrevby`:
  - The scene target after passes 4 and 8–11 and the resolve `0x01DD0000` are clean: palms, sky and vehicles
    are sharp. The grain enters in the final composite `fp EC1909F9FAFF9167`, a motion blur. It reads velocity
    from `0x01650000` as `Y16_X16_FLOAT`, jitters with a 32×32 B8 noise texture (`0x02190000`), takes taps of
    the half-resolution image `0x022D0000` along the velocity, and mixes by `saturate(100·|v|)`. Wrong velocities
    give large jittered blur everywhere, which matches the grain.
  - The velocity pass `fp 4AC194C3498EB3D6` computes the velocity in `h0.xy` and outputs `UP4UB(R0.x)`: on
    NV40, R0 holds the halves H0/H1, so it stores the two halves' bytes in the RGBA8 target. The decompiler kept
    `r[]`/`h[]` separate, so `r[0].x` read 0.
  - **Opt-in `PS3RECOMP_FP_HR_ALIAS=1`** (`rsx_fp_decompiler.c` `fp_alias_scan`/`_rsx_r_from_h`): an R register
    the program never writes, while it writes H(2n)/H(2n+1), is read as those halves packed. Test
    `test_fp_hr_alias.c` (11 checks; a mutation is caught) and its HLSL compiles with glslangValidator. Capture
    `runs/race-chain-hralias-eHpThlGQ`: 9 programs aliased, the velocity pass now writes packed halves (target
    alpha fraction = 1 went 63 % → 0 %). **The grain is unchanged.**
  - Next hypothesis (not tested): the byte path from the RGBA8 target to the `Y16_X16_FLOAT` read. UP4UB stores
    R=lo(x), G=hi(x), B=lo(y), A=hi(y). The engine writes the surface to guest memory as A,R,G,B, and the decode
    reads a big-endian word as Y:X, giving scrambled halves. The hardware order is not derivable here, so a raw
    dump (`RSX_ENGINE_FRAME_CHAIN_RAW_TARGET=0x01650000`, float RGBA `.f32` per full image; frame chain test 48
    checks) is being captured to choose the byte order empirically: the right one gives small, spatially smooth
    velocities.
- **Grainy background FIXED (opt-in), loop 2026-11-29.**
  - Cause: NV40 H/R register aliasing. The velocity passes (`fp 4AC194C3498EB3D6`, `91C778D9E6E20E7D`, and the
    full-screen camera-motion pass `FA53C8513C4E85BB`) write the velocity into `H0.xy` and output `UP4UB(R0.x)`,
    i.e. the two halves' bytes, which the composite's motion blur reads back as `Y16_X16_FLOAT`. With separate
    `r[]`/`h[]` arrays the velocity was garbage. In `runs/race-chain-velraw-71lpKMrr` only the vehicles decoded
    sane, and the static world (the camera-motion pass, which writes R0 itself before H0.xy) was garbage, exactly
    where the grain was.
  - Raw byte analysis (`RSX_ENGINE_FRAME_CHAIN_RAW_TARGET`) confirmed that the engine's existing
    RGBA8 → `Y16_X16_FLOAT` path decodes correctly packed halves as x = G:R, y = A:B; the byte order needed no
    change.
  - **`PS3RECOMP_FP_HR_ALIAS=1`** (`rsx_fp_decompiler.c`, off by default) works per R lane, in program order. A
    lane is H-owned once H writes since its last R write covered both halves; an R write makes it R-owned again;
    a half-lane H write leaves it mixed (reads `r[]`). Reads of r[n] take H-owned lanes from the packed halves
    (`_rsx_ra`/`_rsx_r_from_h`).
    - Two earlier variants were wrong. "R never written" (`runs/race-chain-hralias-eHpThlGQ`) missed the
      camera-motion pass, so the grain stayed. "Whole register, program order"
      (`runs/race-chain-hralias2-dRjPxK7Z`) removed the grain but aliased partial writes in 110 programs,
      including the scene shader, and the image fell to mean 0.087 (4.6× too dark).
    - Test `test_fp_hr_alias.c` (15 checks: off by default; never-written R; R then H; H then R; half-lane H write;
      R1/H2–H3 mapping; byte packing). A mutation is caught and the HLSL compiles with glslangValidator. All other
      suites pass, with and without the switch.
  - **Result, `runs/race-chain-hralias3-JZ4vMiwb`:**
    - Velocity sane on 100 % of written pixels (was 9 %).
    - Display mean RGB (0.40, 0.38, 0.29), the same as before aliasing; exposure c33 = 0.626; no resync.
    - `present.ppm`/`last_live.ppm` show a clean, sunny race (sky, palms, rocks, sand, vehicles, HUD). The agent
      checked this visually; the user has not yet confirmed it on screen.
    - 129 programs contain aliased reads. Any of them could still differ from hardware where lanes are mixed.
  - Remaining visible detail: a thin dark strip at the right edge of the frame (not investigated).
  - Proposal (user decides): export as patch 0016 and enable `PS3RECOMP_FP_HR_ALIAS=1` by default in the runner,
    like 0015.
- **Patch 0016 exported, runner default on (2026-11-29).** `patches/ps3recomp-0016-fp-half-register-aliasing.patch`
  (decompiler + `test_fp_hr_alias.c`) applies cleanly on HEAD + 0013–0015. On that clean base: alias test 15/15,
  HLSL compiles with glslangValidator, the draw-engine suite passes with and without the switch, and the
  feedback test passes 50/50. `port/main.cpp` sets `PS3RECOMP_FP_HR_ALIAS=1` unless the variable is set. A
  defaults-only capture without the variable (`runs/race-chain-defaults-hy5yomYg`) shows 130 programs aliased,
  velocity sane on 100 % of written pixels, display mean (0.41, 0.38, 0.29) and no resync.
- **Right-edge dark strip FIXED (opt-in), loop 2026-11-29.**
  - Cause: the title renders the race into 1265×711 of its 1280×720 targets (scene draws: viewport scale
    632.5/−355.5, scissor 2530×711 on the 2×1 AA surface). In `runs/race-chain-defaults-hy5yomYg` the last 30
    columns of `0x00750000` are identical before and after the scene pass, i.e. never rendered. The post passes
    read the targets through smaller textures (2532×712, 1266×712, same base and pitch). The engine bound the
    whole surface, so normalised coordinates spanned 1280 and the composite pulled the stale columns in.
  - **Opt-in `PS3RECOMP_ENG_SAMPLE_SUBRECT=1`** (`rsx_draw_engine.c` `eng_sample_subrect`): a read of another
    pass's colour surface that names its top-left region (same base and non-zero pitch, same texel layout,
    linear 2D, one level, smaller than the surface) samples a cropped copy (`color_snapshot_rect`). The copy is
    cached per surface version, invalidated by draws, clears and guest writes, and never released while another
    unit of the same draw uses it. Tests in `test_color_feedback_subrect.c` (now 39 checks: off by default, crop
    region, reuse, replacement, release, whole-size and pitch rejections; a mutation is caught). All other suites
    pass, with and without the switch.
  - **Result, `runs/race-chain-edge-7vjjqNIp`:** the composite's last 40 columns are flat (68–70, previously a step
    from ~78 to ~60 at x ≈ 1250); there is no visible strip, brightness is unchanged and there was no resync. The
    agent checked this visually; it is not yet confirmed on a host screen.
  - Proposal (user decides): export it as patch 0017 and enable it by default in the runner, as with 0015/0016.
- **Patch 0017 exported, runner default on, confirmed by the user on screen (2026-11-29).**
  - `patches/ps3recomp-0017-cropped-render-target-reads.patch` contains:
    - the backend hook `color_snapshot_rect` (Vulkan `vk_eng_color_copy`);
    - `PS3RECOMP_ENG_SAMPLE_SUBRECT` for reads of other surfaces, default on in `port/main.cpp`;
    - the earlier own-target variant `PS3RECOMP_ENG_FEEDBACK_SUBRECT` (still off);
    - `test_color_feedback_subrect.c` (39 checks).
  - It applies cleanly on HEAD + 0013–0016; the draw-engine suite passes with and without the switch, and the Vulkan
    backend compiles.
  - Defaults-only capture `runs/race-chain-defaults17-JQ1P3w1R`: the right edge is a smooth gradient and there was
    no resync.
  - The user confirmed on screen that the race looks good. Remaining: some surfaces still show placeholder
    textures.
- **Black boxes behind vehicles FIXED (opt-in), loop 2026-11-29.**
  - User report: "a black box … where exhaust should be" on vehicles and the track.
  - Cause: the soft-particle pass (`fp 31CD4E6492C77C8C`, alpha blend, scene depth as `t0`) gets its alpha
    from `t1`, a **3D** B8 density volume (8×8 / 16×16 × depth, remap `A9FF`).
  - The Vulkan backend had no `texture_create_3d`/`texture_upload_3d`. The engine therefore used its fallback (first
    slice as a 2D texture), `eng_volume_mask` was 0, and the program sampled it in 2D, so the alpha was wrong and the
    particles were hard dark rectangles.
  - **Fix, `PS3RECOMP_VK_TEXTURE_3D=1`** (`rsx_vulkan_backend.c`, off by default; the hooks are installed only
    then): `VK_IMAGE_TYPE_3D` images and 3D views (a view kind in `vk_eng_make_view`), per-slice uploads
    (`vk_eng_upload_region_z`), detection of `Texture3D` units (`vk_eng_vol_units`) using the split descriptor
    layout like cube units, and a 1×1×1 transparent dummy.
  - Test `test_vulkan_texture_3d.c` (CMake target, needs a Vulkan device): 10 checks on the host GPU. Each of the
    four slices is sampled at its depth, the hooks are present only when asked for, out-of-range and 2D uploads are
    refused, and an unbound unit reads the dummy. A mutation (uploads ignore z) gives 4 failures.
    `test_vulkan_direct_present` and all CPU suites pass.
  - **Result, `runs/race-chain-tex3d-9vz0cizE`:**
    - the particle program now declares `Texture3D` (3 programs in total);
    - the dark rectangles of `runs/race-chain-defaults17-JQ1P3w1R` are replaced by soft dust plumes behind the
      vehicles (agent visual check; the frames differ);
    - brightness unchanged, no resync.

    Awaiting the user's on-screen confirmation.
  - Proposal: patch 0018, with the runner default on.
- **Patch 0018 exported, runner default on, confirmed by the user on screen (2026-11-29): "exhaust looks great
  now".**
  - `patches/ps3recomp-0018-vulkan-volume-textures.patch` (Vulkan 3D textures, `test_vulkan_texture_3d.c` and its
    CMake target) applies cleanly on HEAD + 0013–0017. Built from that clean tree, the GPU test passes 10/10.
  - `port/main.cpp` sets `PS3RECOMP_VK_TEXTURE_3D=1` unless the variable is set.
  - Defaults-only capture `runs/race-chain-defaults18-Ufn0v6XS`: 3 programs with `Texture3D` (including the
    particle pass), display mean (0.40, 0.38, 0.29), no resync.
  - Next, from the user: textures look blurry / low detail with missing detail everywhere (loop objective). Also
    planned: higher resolutions (ROADMAP.md).
- **Texture quality, loop iteration 1 (2026-11-29): the LOD bias was dropped.**
  - Survey of the scene passes' guest textures (`runs/race-chain-defaults18-Ufn0v6XS/chain.txt`): most mipmapped
    textures request a **LOD bias of −0.80** (TEXTURE_FILTER bits 0–12, signed, 1/256), min filter
    LINEAR_MIPMAP_NEAREST, LOD 0–15. Anisotropy is 1× for nearly all; two draws ask for 2×.
  - `eng_decode_sampler` ignored the bias, so every such texture sampled about 0.8 levels too coarse (≈1.7× softer).
  - **Opt-in `PS3RECOMP_ENG_LOD_BIAS=1`:** the engine decodes it into the new `rsx_be_sampler_desc.lod_bias`, and
    the Vulkan sampler sets `mipLodBias`, clamped to `maxSamplerLodBias`; the bias is part of the sampler cache key.
  - Tests:
    - `test_color_feedback_engine.c` 70 checks: the decode is signed, off by default, range ±16.
    - New GPU test `test_vulkan_sampler_bias.c` (6 checks): an 8×8 texture with red/green/blue mips drawn into
      2×2 gives level 2 without bias and level 1 with −1; a mutation is caught.
    - The 3D and present GPU tests and all CPU suites pass.
  - Capture `runs/race-chain-lodbias-wCjfvwa3`: whole-frame mean |Laplacian| 11.2 vs 7.9 and resolve 19.0 vs 12.8
    against `defaults18`, but **the frames differ** (a side camera on the bike in the bias run), so this is
    indicative only. Visually, sand and bike detail are crisper. Brightness is normal, with no resync.
  - Awaiting the user's on-screen judgement. Anisotropic filtering (control0 bits 4–6) is still not decoded and is a
    separate, smaller step.
- **Texture quality, iteration 2 (2026-11-29): the user says the ground still looks the worst after the LOD bias.**
  - Terrain shader `fp 2FF44DEB73D5526A` (54 draws, 4× 1024² DXT1 layers + 2 normal maps): tiling constants are
    plausible (base 0.5, detail ×2), and the 1×1 texture on unit 4 is plain white (not a missing mask).
  - The game samples with min filter LINEAR_MIPMAP_NEAREST and no anisotropy, so at grazing angles a single coarse
    mip smears.
  - Added:
    - the engine decodes the title's anisotropy (control0 bits 4–6 → 1/2/4/6/8/10/12/16, `max_aniso`);
    - the Vulkan device enables `samplerAnisotropy`;
    - `PS3RECOMP_VK_ANISO` (unset = off; 1 = the title's own request; N = at least N on mipmapped textures, capped
      at the device limit; pure helper `vk_eng_effective_aniso`).
  - Tests: CPU 73 and sampler GPU test 12 (also with `PS3RECOMP_VK_ANISO=16`); the other suites pass.
  - Capture `runs/race-chain-aniso-Azg69LSH` (bias + 16×): no side effects (no resync, normal brightness). The ground
    comparison is inconclusive because the frame is a moving side camera with motion blur; headless captures do not
    control the camera. The user's on-screen judgement is needed.
  - Remaining softness is partly inherent: native 720p (the race at 1265×711) scaled to the window. Higher
    resolution is on the roadmap.
- **Patch 0019 exported, runner defaults on (2026-11-29).** `patches/ps3recomp-0019-texture-lod-bias-anisotropy.patch`
  (engine LOD-bias and anisotropy decode, Vulkan `mipLodBias`/anisotropy with the device feature, CPU and GPU tests)
  applies cleanly on HEAD + 0013–0018. In the clean tree: feedback test 57/57, sampler GPU test 12/12, 3D test 10/10,
  draw engine passes. `port/main.cpp` sets `PS3RECOMP_ENG_LOD_BIAS=1` and `PS3RECOMP_VK_ANISO=16` unless they are set.
  Defaults-only capture `runs/race-chain-defaults19-wUJX1vCG`: normal brightness, no resync (these switches leave no
  trace in captured shaders, so this checks only that the defaults run cleanly). The user confirmed on screen: "it
  looks better", but the ground still looks low-resolution.
- **Loading time, first measurement (same run, about 70 s into the race loading screen):** the process is mostly
  **idle**. The busiest thread is at 19 % of a core and the whole process at about 27 %. Thread states over 5×1 s
  samples: ~23 threads in `futex_wait`, **~18 in `hrtimer_nanosleep`** (timed sleeps), a few in poll; almost none
  running. Hypothesis: sleep-polling waits (SPU/PPU work queues or the title's timer waits) add latency per loading
  step. `perf` cannot attach to a running game (yama `ptrace_scope` = 1); next, the game is launched as a child of a
  gdb stack sampler to see which code sleeps.
- **Loading time FIXED (patch 0020, 2026-11-29): 102 s → 10–11 s.**
  - Baseline without a profiler: 102 s from the vehicle confirm to the first race-sized frame
    (`runs/race-chain-polltop-*`; 104 s under gdb in `runs/race-chain-loadprof-P3h0TTan`).
  - New tools:
    - `tools/stack_sampler.py`: gdb as the parent, timer → SIGUSR2, `handle SIGUSR2 stop print nopass`. Three
      pitfalls: gdb holds the Python GIL during `run`, it swallows an external SIGSTOP, and `noprint` implies
      `nostop`.
    - `tools/race_capture.sh`: `PROFILE_STACKS=1`, the menu clock starts at the game's first output, and
      `timing.txt` records the loading time.
  - Findings:
    - The steady usleep pollers (tids 12, 15–18, 2, 20) are service threads, identical while racing.
    - The main thread was in `sys_lwcond_wait` in 25/26 stack samples, with ~8 other threads waiting there too.
    - In `ppu_sysprx.cpp` the lwcond signals were no-ops and the wait was release → `Sleep(1)` → reacquire, so every
      hand-off cost ~1 ms.
  - **Fix `PS3RECOMP_LWCOND_WAKE=1`** (`runtime/ppu/lwcond_wake.h`): per-address generations in hashed buckets with a
    host condvar. The wait snapshots the generation before releasing the lwmutex, then waits for a change or 1 ms
    (never later than before); signal / signal_all / signal_to bump the generation and notify.
  - Test `runtime/ppu/tests/test_lwcond_wake.cpp`: 5 checks; a mutation is caught.
  - **Result:** race loading 11 s and 10 s (`runs/race-chain-lwwake-fFsNMi62`, `runs/race-chain-lwwake2-2aieChiv`),
    normal picture, no resync.
  - The runner enables it by default (`port/main.cpp`).
- Defaults-only check `runs/race-chain-defaults20-*`: race loading **9 s** without setting the variable (the runner's
  default is active), normal picture, no resync.
- **Higher resolutions, loop iteration 1 (2026-11-29): opt-in `PS3RECOMP_RES_SCALE=<1..4>` works at 2×.**
  - Design: the engine and guest memory stay at guest size; `rsx_draw_engine_res_scale()` is the single source.
  - Vulkan backend:
    - colour and depth targets are allocated at S× (initial seed upscaled);
    - viewport, scissor, `color_snapshot_rect` and `depth_snapshot` are multiplied by S;
    - colour readbacks box-average each S×S block back to guest size (RGBA8, FP16, FP32), so the CPU write-back
      (0015) and captures stay right; depth readbacks take one sample per block;
    - `color_target_write` upscales.
  - Shaders that read WPOS get `input.position.xy *= 1/S` at the top of main (`rsx_fp_apply_wpos_scale`), applied
    after the AA-grid step so the scale line runs first.
  - Tests:
    - `test_fp_wpos_scale.c`: 7 checks.
    - New GPU test `test_vulkan_res_scale.c`: 8 checks (an 8×8 image for 4×4, the guest viewport's left half, exact
      write round-trip, 2×2 averaging, scaled crop and depth).
    - All other suites pass.
    - Known: `test_rsx_draw_engine` has one check that assumes scale 1 (WPOS program text unchanged) and fails by
      design when run with `PS3RECOMP_RES_SCALE=2`.
  - Capture `runs/race-chain-res2-puKMOf9e`: loading 10 s, no resync, normal brightness. The headless output is
    720p, so the 2560×1440 render is downsampled (SSAA): geometry, post-processing and HUD line up, edges are
    smooth, and the sand is finer.
  - Not yet seen on screen; only a window larger than 720p shows the full resolution. Point sprites and line widths
    are not scaled yet.
  - Follow-up noticed: gcc `-Wformat-truncation` on the decompiler's 640-byte rhs buffer with 320-byte operands
    (since 0016); real operands are far shorter, but enlarge rhs/line buffers to remove the latent truncation.
- **Quit hang caused by patch 0020, fixed (2026-11-29).** User: closing the game window (while racing) "crashes".
  - Reproduced with a windowed run ended by SIGTERM (same `ps3_host_quit` path as a window close), at scale 1 and 2:
    "[quit] … -> exit 0" was printed, but the process kept running until SIGKILL (exit status 137).
  - gdb stack sampling of the hung process: the quitting thread sat in `exit` → static destructor →
    `std::condition_variable::~condition_variable` → `pthread_cond_destroy`. That is the static `Bucket` array in
    `lwcond_wake.h`: glibc waits for waiters that never stop, because the guest threads loop in `sys_lwcond_wait`.
  - Fix: the buckets are allocated once (`new`) and never destroyed.
  - Regression test: a child process exits while 16 threads loop in waits. The old code hangs 3/3, the fix exits 3/3;
    the test now has 6 checks.
  - Verified windowed: the game exits 3 s after the close, with status 0.
  - Patch 0020 on `main` contains the bug; the fix is to go out as patch 0021.
- **Resolution scale fix:** the present path still went through a 1280×720 offscreen image (`s_vk.color`), so the
  extra resolution was discarded before the window. `s_vk.width/height` are now the scaled offscreen size, while
  `guest_w/guest_h` stay for the window's first size and the engine's canvas (GPU test 9 checks). The user also
  reports **artefacts at 2× and 3×: lines/seams, shifted effects, flicker/noise** (not yet investigated).
- **2× speckles traced to the scaled shadow map (2026-11-29).** The 2× frame had single-pixel dark and bright
  speckles: 0.214 % of pixels against 0.010 % native (3×3-median outliers > 0.2 luma).
  - The resolution scale is now per target (`vk_eng_obj.rs`); viewport and scissor are stored in guest units and
    scaled at the draw by the bound target's factor.
  - With `PS3RECOMP_RES_SCALE_FILTER=screen`, only 16:9–32:9 targets at least 180 high are scaled. This leaves the
    1024×2048 RGBA8-packed shadow map, LUTs and small buffers at guest size.
  - Capture `runs/race-chain-res2filt-080J0iGC`: speckle 0.018 %, loading 10 s, no resync.
  - Open: WPOS-reading shaders still divide by the global scale, which is wrong if one draws into an unscaled
    target; the next step is to make the filter the default when the scale is above 1.
- **2× artefacts fixed (2026-11-29).** Capture `runs/race-chain-res2pt-G0aASu3J`: speckle 0.039 % (native 0.010 %,
  everything-scaled 0.214 %), smooth motion blur, HUD aligned, loading 11 s, no resync.
  - **Filter on by default:** `rsx_draw_engine_res_scale_for(w,h)` in the engine is the single rule, also used by the
    backend: screen-shaped targets only (16:9–32:9, h ≥ 180); `PS3RECOMP_RES_SCALE_FILTER=all` scales everything.
    The WPOS divide now uses the bound target's factor (`s_draw_rs`, part of the pipeline key).
  - **Motion-blur dashes:** a `Y16_X16_FLOAT` read of an RGBA8 target goes through `eng_surface_to_guest`, i.e. a
    readback. The 2× readback averaged each block byte by byte, which corrupts packed half-floats. RGBA8/BGRA8
    readbacks now take one sample per block; FP16/FP32 still average.
  - GPU test `test_vulkan_res_scale`: 14 checks (rule, unscaled-target viewport, packed data intact).
  - Known: a small unscaled colour target bound with a large scaled depth target would mismatch (none seen).
- **RPCS3 reference comparison (2026-11-29).** RPCS3 now runs headless for side-by-side checks:
  - Setup: gamescope `--backend headless` with a separate config in `runs/rpcs3-ref/` (git-ignored; keyboard pad
    handler, scratch `dev_hdd0`). It must not live under `/tmp`: RPCS3 refuses temporary locations.
  - The user's config names a Steam Deck GPU ("AMD Custom GPU 0405"), which made RPCS3 swap renderers in a loop
    here; the copy sets the RX 7900 XTX.
  - Screenshots via `GAMESCOPE_WAYLAND_DISPLAY=gamescope-0 gamescopectl screenshot <path>`; keys via
    `DISPLAY=:2 xdotool` (Cross = X).
  - Compared Kanaloa Bay at race start (RPCS3 timer 00:01.06, port 2× 00:00.96), both downscaled to 1280×720.
  - **Brightness/contrast:** the port is darker and flatter: mean RGB 101/94/74 vs 131/127/100, std about 45 vs
    66, HSV value 107 vs 142. The sky is dark slate blue in the port and bright light blue in RPCS3. Suspects:
    exposure still too low, a missing or weak bloom/glow add, or a gamma step.
  - **HUD:** timer, position and lap digits are much smaller in the port and drawn on plain dark bands; RPCS3 shows
    large bold digits on torn-edge plates. This is independent of the resolution scale. Suspect the HUD glyph/quad
    size path (cellFont HLE scale, or sprite sizing).
  - Shadows, reflections and model detail need a closer same-viewpoint comparison.

## Round 8, brightness and sky, iteration 1 (2026-11-29)

- **Observations** (`runs/race-chain-defaults20-oafvBbZs`, defaults, native):
  - The final composite (`fp EC1909F9FAFF9167`) multiplies by the alpha of the 160×90 bloom target `0x02292B00`
    (mean 0.87). That alpha is the game's vignette, `1 − saturate(|uv| − 0.5)²` in the bright pass
    (`fp 02D4E0D36E7BA035`), so it is by design.
  - The bloom colour is zero everywhere. The bright pass is `max(hdr − 8, 0)`, and the HDR downsample (pass 12,
    `fp AE397AC498368494`) peaks at 4.4.
  - The HDR downsample decodes the scene's MRT target 1 (`0x01650000`, the colour ×1/16) as `16·B²`.
  - The scene shaders (packer on) wrote **both** MRT targets through the sRGB encode.
  - The adaptation pass (`fp C36C9A30D4C925C2`, 16×16 `0x07EC6D80`) computes exposure ≈ `0.7·(0.3/√L − 1) + 1`.
    It gave c33 = 0.646.
  - Linearised luma percentiles suggested RPCS3 runs at about 2× our exposure.
- **Hypothesis:** the sRGB encode of the luminance copy (target 1) inflates the measured L (`sRGB(x)²·16` > x),
  so exposure drops.
- **Opt-in `PS3RECOMP_FP_SRGB_MRT_MASK=<hex>`** (`rsx_draw_engine.c`, `rsx_fp_apply_srgb_output_mask` in
  `rsx_fp_decompiler.c`, part of the pipeline key when not F):
  - It selects which MRT targets the packer's sRGB conversion encodes; the default is F, all targets.
  - Test `libs/video/tests/test_fp_srgb_mrt_mask.c`: **12 checks**.
  - Existing suites pass: draw engine (3 modes), framebuffer sRGB, frame chain 48, feedback 73, subrect 39.
- **Result, `runs/race-chain-srgbmask-FvRZcqYf` (`=1`, encode target 0 only):**
  - c33 = **2.49** (was 0.646).
  - Display mean RGB **147/139/114**, std **66.4**. RPCS3 `race3.png` has 133/128/100 and std 65.9; the defaults
    capture had 102/95/74 and std 46.6.
  - Luma median 140 (RPCS3 142).
  - The sky is light blue and colours look natural.
  - The frame is the start-grid camera, not the chase view, so the brightness comparison is indicative.
  - Bloom is still zero.
- **Unknowns:**
  - What the real RSX writes to MRT targets 1–3 with the packer on. A gamma-2 (`sqrt`) encode would make the
    title's `x²` decode exact and give an exposure between 0.65 and 2.49.
  - Whether RPCS3 shows bloom in this scene.
  - Whether the remaining ~10 % excess, slightly lifted shadows (p5 34 vs 18) and bright highlights
    (p95 241 vs 212) come from the different frames or from the encode choice. A matched chase-view comparison
    would tell.
- **Proposal, not done:** make `PS3RECOMP_FP_SRGB_MRT_MASK=1` the runner default after the user's on-screen check.

## Round 8, HUD size, iteration 1 (2026-11-29)

- **Observations** (`runs/race-chain-defaults20-oafvBbZs`, `runs/race-chain-hud-6nEcsh5v`):
  - The HUD plates have RPCS3's size and position; only the glyphs are ~40 % size.
  - The HUD vertex program passes screen positions through (`o0.xy = v0.xy`, pipe 103), so the CPU lays the HUD
    out.
  - cellVideoOut reports 720p 16:9 correctly.
  - The text comes from cellFont with the disc fonts `kab_plain.ttf` and `framdcn.ttf`. All 16 imported cellFont
    NIDs are identified by name hash; none sets a DPI.
- **Trace** (`PS3_FONT_SCALE_TRACE=<n>`, new diagnostic in `libs/font/cellFont.c`; `runs/race-chain-fonttrace-AGBRjJZo`):
  - The game requests 13–70 px sizes.
  - At 25 px, `kab_plain` digits came back 9–11 px tall with a 5.9 px advance.
- **Cause:**
  - The HLE scaled with stb_truetype's `ScaleForPixelHeight` (pixel size = ascent − descent).
  - libfont is FreeType-based, where the pixel size is the em square.
  - `kab_plain.ttf` has hhea 4246/−1282 at 2048 units per em, a 2.7-em span, so its glyphs came out at 0.37×.
    `framdcn.ttf` spans 1.13 em, so it was only mildly small.
- **Opt-in `PS3RECOMP_FONT_EM_SCALE=1`** (`cellfont_pixel_scale` / `cellfont_em_scale_enabled` in `cellFont.c`,
  used by `font_get_stb_scale` for metrics, layout and rendering alike):
  - Test `libs/font/tests/test_font_em_scale.c`: **9 checks**, synthetic metrics.
  - The existing font tests pass.
- **Result:**
  - `runs/race-chain-fontem-z5sYBqX6`: digits at 25 px are 24–30 px. The countdown "1" is large and yellow
    italic.
  - `runs/race-chain-fontem2-BnHKktaY` (frame later in the race): the timer, Pos./Rd. digits, boost gauge label
    and the "Zurück zur Strecke" prompt match RPCS3's size and placement (agent visual check against
    `runs/rpcs3-ref/race3.png`).
- **Unknowns:**
  - The torn-edge plate look is close but not checked pixel by pixel.
  - Whether menus that use `framdcn.ttf` change noticeably; they should grow by about 13 %.
- **Proposal, not done:** make it the runner default as patch 0024 after the user's on-screen check, including
  the menus.

## Performance: race frame rate (2026-11-29)

- **Baseline:**
  - Headless, defaults through patch 0024; `PS3RECOMP_VK_FPS=1`, guest frames per second.
  - Menus ~77–80, race loading ~33, start-grid intro 11–15.
  - **Racing after the countdown: ~3 fps** (`runs/race-chain-perf-GcmwHgac`, `runs/race-chain-perfovl-fPmWEYx3`).
- **Tools added (local, `tools/race_capture.sh`):**
  - `PROFILE_PERF=1`: perf, paused, then 20 s of racing. Only plain `-e cpu-clock:u` opens here; `-F` and `-g`
    fail with `perf_event_paranoid=2`.
  - `PROFILE_STACKS=race`: gdb stack samples from 20 to 40 s into the race.
  - Profile runs end after their window.
- **CPU profile** (`runs/race-chain-perfrec-3FpNefNh`):
  - `spu_overlay_note_get` took 14 % of CPU, plus ~5.6 % in rwlock calls. Its embedded-module scan compared every
    16-byte offset of every SPU GET with every module head.
  - Opt-in `PS3RECOMP_SPU_OVL_FILTER=1` (`runtime/spu/spu_channels.c`) adds a hashed head bitmap. Test
    `runtime/spu/tests/test_spu_ovl_filter.c`; the existing overlay and lifted-start tests pass on and off.
  - It removes that cost from the profile (`runs/race-chain-perfovl-fPmWEYx3`) **but not from the frame rate**:
    the game used only ~22 CPU-seconds in 20 s, so it was not CPU-bound.
- **Where the time went:**
  - Stack samples (`runs/race-chain-stacksrace-BsPvytNd`): the main thread (T1) is in `sys_timer_usleep` from
    `func_0072E1E0` in 36/38 samples.
  - `PS3_POLLTOP`/`PS3_WAIT_OBJ`/`PPU_WWATCH` (`runs/race-chain-polltop-NR6aVd84`,
    `runs/race-chain-waitobj-oCOEvis7`, `runs/race-chain-wwatch-2Czn9su4`) show it polls the GCM control block's
    REF word at `0x20002008`, which the HLE writes as the RSX consumes commands. So **the game waits for the RSX**.
  - A usleep(30) really takes ~90 µs; that is not the cause.
  - The RSX thread is in `vk_submit_and_wait` from `vk_eng_draw` in 31/38 samples: every draw is submitted and
    waited for on its own, over 1000 round trips per race frame.
- **Test `VK_DRAW_BATCH=1`** (an existing toolkit option, off by default; up to 512 draws per submission, never
  tried on this title before):
  - `runs/race-chain-batch-4cf1od2q`: intro **~23–25 fps** (was 11–15); **racing 7–12 fps** (was ~3).
  - The picture is correct: exposure, sky and HUD as with 0023/0024 (agent visual check of `last_live.ppm`).
  - Error lines are unchanged: only the 313 offline `cellNetCtl` lines that the baseline has too.
- **Proposal, not done:** make `VK_DRAW_BATCH=1` the runner default after the user's on-screen check, and keep
  `PS3RECOMP_SPU_OVL_FILTER=1` as a CPU saving.
- **Next lead:** after batching, find what still keeps racing under 30 fps. Re-run `PROFILE_STACKS=race` with
  batching on and look for remaining forced flushes (readbacks such as the 0015 write-back at each present,
  feedback copies and uploads that still submit and wait).

### Performance iteration 2 (2026-11-29): render-pass merging

- **Observations with batching on** (`runs/race-chain-stacksbatch-SLPlQqMn`):
  - The main thread still polls the GCM REF word in 31/38 samples.
  - The RSX thread waits in `vk_eng_flush` → `vk_submit_and_wait` (17/38), texture-bind submits (3) and depth
    readbacks (2).
  - `VK_DRAW_BATCH_MAX=1024` changed nothing: racing 7–11 fps (`runs/race-chain-batch1024-3A2kGIJg`). So the
    number of flushes is not the cost; the GPU time behind each flush is.
- **Cause:** every batched draw began its own render pass behind a full memory barrier
  (`vk_cmd_after_everything`), so the GPU ran a frame's ~1400 draws strictly one after another.
- **Opt-in `PS3RECOMP_VK_RP_MERGE=1`** (`rsx_vulkan_backend.c`, `s_rpm`/`vk_rp_close`):
  - A batched draw into the same render pass and framebuffer as the open one continues it, with no barrier,
    unless it samples one of its own colour or depth targets.
  - The open pass is ended in `vk_cmd_after_everything`, `vk_barrier_image_on` and `vk_submit_and_wait`, which
    every other recorder goes through; `vk_begin` resets the state.
  - The batching log line now also counts passes and merged draws.
  - GPU test `libs/video/tests/test_vulkan_rp_merge.c`: **12 checks** (merge, draw order, a clear in between, a
    target switch, the submit closes). `test_vulkan_res_scale` still passes 14.
- **Result** (`runs/race-chain-rpmerge-o47B5wXi`):
  - Intro **~32–34 fps** (was ~24); **racing 14–21 fps** (was 7–12; ~3 before batching).
  - 2,097,430 of 2,283,148 draws merged (92 %); 185,718 render passes.
  - No Vulkan errors. The picture is correct (agent check of `last_live.ppm`: exposure, sky, HUD, boost gauge).
- **Next lead:** with merging, the remaining waits are the per-flush submit-and-wait (synchronous, every 512
  operations), texture-bind submits (`sink_bind_textures` → `vk_eng_submit_and_wait`), and depth or colour
  readbacks.
  - Make the flush asynchronous: double-buffer the batch rings and command buffers, wait only when they are
    reused or when the guest needs bytes.
  - Find why texture binds submit.

### Performance iteration 3 (2026-11-29): where the RSX thread's time goes after merging

- **Stack samples** (`runs/race-chain-stacksmerge-XQUl9zu1`, racing 15–21 fps):
  - The main thread polls the GCM REF word in 17/38 samples (was 31).
  - The RSX thread is mostly CPU-busy now (texture binds, vertex fetch, draw recording), and idle in the frame
    clock in 5/38.
- **CPU profile of the RSX thread** (`runs/race-chain-perfmerge-1ZlsvOqe`; it is now the busiest thread, ~74 % of a
  core):

  | Stage | Share |
  |---|---|
  | Vertex fetch and remap | 23 % |
  | Texture decode, bind and hash | 23 % |
  | libc (memcpy) | 14 % |
  | FIFO and method dispatch | 11 % |
  | Shader and pipeline lookup | 11 % |
  | Vulkan driver | 5 % |
  | Depth readbacks | 4 % |

- **Texture cache counters** (new diagnostic `RSX_ENGINE_TEX_STATS=1` in `rsx_draw_engine.c`;
  `runs/race-chain-texstats-JVLumxHO`), per frame while racing:
  - 9,000–13,000 binds, all cache hits except ~3 re-uploads after a content change.
  - 0 new entries and **0 evictions**; the cache holds 481/1024.
  - A larger cache (`RSX_DRAW_ENGINE_TEXTURE_CACHE`, with `VK_ENG_MAX_OBJ` raised alongside) would not help.
- **Next:**
  - (1) Skip rebinding texture units whose state is unchanged since the last draw: 7–9 binds per draw, mostly
    repeats.
  - (2) The ~3 changed textures per frame: find their sizes and formats, and decode only what changed or decode
    on the GPU.
  - (3) Vertex fetch and remap.

### Performance iteration 4 (2026-11-29): texture-bind memo, no measurable gain

- Opt-in `PS3RECOMP_ENG_BIND_MEMO=1` (`rsx_draw_engine.c`, `s_bind_memo`/`s_bind_epoch`):
  - A unit whose registers repeat within a frame reuses its last plain-cache result.
  - The memo is dropped on a new frame and whenever a surface or depth target is created.
  - Test `libs/video/tests/test_tex_bind_memo.c`: 7 checks. The draw engine, frame chain, feedback, subrect and
    sRGB suites pass with the memo off and on.
- Result (`runs/race-chain-bindmemo-lm2h3CBH`):
  - Racing 15–23 fps against 14–21, within run-to-run variation.
  - `sink_bind_textures` is unchanged in the profile (1.16 % against 1.19 % of all samples), so consecutive draws
    mostly bind different textures per unit and the memo rarely hits.
  - Keep it opt-in; do not make it a default.
- Next: vertex fetch and remap (23 % of the RSX thread).

### Performance iteration 5 (2026-11-29): wake the FIFO walker on PUT stores

- **Observation:**
  - The port's `frame_clock` (`port/main.cpp`) drains the FIFO only when kicked or after `cellGcm_fifo_kick_wait(4)`
    times out.
  - The game advances PUT with plain stores, which do not kick, so each REF fence wait can cost up to 4 ms.
  - Toolkit kicks for this exist but are off: `PS3RECOMP_GCM_PPU_PUT_KICK=1` (a PPU store of the put word) and
    `PS3RECOMP_GCM_SPU_PUT_KICK=1` (an SPU transfer over it). Both have tests in the toolkit.
  - Not pursued: an F16C half→float fast path. The scalar decode flushes denormals, and the whole half path is ~4 %
    of the RSX thread, below what a race can measure.
- **Result** (`runs/race-chain-putkick-Epybgo0c`, both kicks on):

  | Run | Racing, mean of 20–40 s | Intro |
  |---|---|---|
  | `putkick` | **21.6 fps** | 36–40 fps |
  | `rpmerge` | 19.8 fps | ~33 fps |
  | `stacksmerge` | 18.2 fps | |
  | `bindmemo` | 20.4 fps | |

  - About +8 % while racing; one run, so modest.
  - The picture is correct; no Vulkan errors or resyncs.
- **Proposal, not done:** turn both kicks on in the runner after the user's on-screen check.
- **Remaining for 30 fps:** RSX-thread CPU work (vertex fetch and copy, texture binds, dispatch). Next ideas:
  fetch vertices straight into the batch ring, a hashed surface lookup for texture binds, and cheaper method
  dispatch.

### Performance iteration 6 (2026-11-29): fragment-program scan memo

- **Observation** (`runs/race-chain-putkick-Epybgo0c` profile, RSX thread): fragment-program scans ran on every
  draw:
  - `rsx_fp_structural_hash` 4.6 %, `rsx_fp_program_size` 1.8 %, gamma and expand unit scans 2.1 %, plus the
    texture-unit scan.
  - About 11 % together, for a few programs serving ~1400 draws a frame.
- **Opt-in `PS3RECOMP_ENG_FP_MEMO=1`** (`rsx_draw_engine.c`, `eng_fp_memo`, validated in `eng_guest_programs`):
  - 64 direct-mapped entries keyed by the program address. Each holds a copy of the ucode and its size,
    structural hash and sampled units, plus the gamma and expand results keyed on their per-draw input masks.
  - An entry is used only while memcmp says the guest bytes are unchanged. Tiled programs are not memoised.
  - With the memo, the pipeline key mixes the memoised hash with FNV.
  - Test `libs/video/tests/test_fp_memo.c`: 5 checks (repeat draws, an in-place rewrite builds a new pipeline,
    restoring the bytes finds the first). The draw engine, frame chain, feedback, subrect and sRGB suites pass with
    the memo off and on.
- **Result** (`runs/race-chain-fpmemo-hlSq8Pcf`):
  - The scans are gone from the profile (structural hash 4.6 % → 0.23 %).
  - Racing mean (20–40 s) **22.4 fps** against 21.6, a small gain within run-to-run variation; intro 37–40.
  - The picture is correct; no errors.
- **Proposal, not done:** default on with the next batch, since it costs nothing and removes CPU work.
- **Next:** `vk_eng_depth_readback` (3.8 % of the RSX thread and a synchronous GPU wait). Find which depth reads
  need guest bytes, and whether they can stay on the GPU. Then the vertex path.

### Gamepad not detected (2026-11-29), a host issue

- **The device:** the user's Aolion K10 USB receiver enumerates as an Xbox 360 controller (`045e:028e`, manufacturer
  "ZhiXu"; `lsusb`, kernel log). Its XInput interface (class `ff`) has no driver bound, and there is no input device.
- **The cause:**
  - The running kernel is `7.3.5-2-cachyos`, but the installed package is `linux-cachyos 7.3.6-3`, and
    `/lib/modules/7.3.5-2-cachyos` no longer exists.
  - So `xpad` (`CONFIG_JOYSTICK_XPAD=m`) cannot load until a reboot into 7.3.6-3, which ships
    `kernel/drivers/input/joystick/xpad.ko.zst`.
- **Fix (the user):** reboot. Expect `[cellPad] SDL controller connected ...` in the game's output.
- The receiver also alternated between "Controller" and "Receiver Update" in the kernel log, a mode or firmware
  switch on the pad.

### Performance iteration 7 (2026-11-29): scene depth read as colour on the GPU

- **Observation:**
  - `RSX_ENGINE_TEX_STATS=1` (extended): ~1.9 times a frame the scene depth (`0x00ED0000`, 2560×720 Z24S8) is
    sampled as A8R8G8B8 (fmt 0xA5), for soft particles and post effects (`runs/race-chain-depthstats-HDQcrl1E`).
  - Each read stored the whole depth target into guest memory: a submit-and-wait, a readback and a CPU
    conversion of ~3.5 M pixels a frame.
  - The engine's GPU path (`eng_zdepth_as_color`) declined only because the Vulkan backend had no
    `depth_as_color` hook (`runs/race-chain-depthwhy-h9aa79no`: `hook 0`, every other condition met).
- **Opt-in `PS3RECOMP_VK_DEPTH_AS_COLOR=1`** (`rsx_vulkan_backend.c`, `vk_eng_depth_as_color`):
  - The depth is copied into the depth object's own R32F texture (`depth_copy`, via `vk_eng_depth_copy`, shared
    code with the snapshot but not its texture).
  - One draw through the engine's pipeline path packs R = bits 15..8, G = 7..0, B = 0, A = 23..16 of
    round(d·0xFFFFFF). The rounding is exact, in two 32-bit integer halves.
  - Only the bound state is saved and restored. Results are COLOR objects flagged `conv`, which `texture_release`
    accepts.
- **Two bugs found on the way** (both runs kept as evidence):
  - (a) `runs/race-chain-depthgpu-Gtyxyxjh` segfaulted in the driver: restoring the whole `s_e2` struct
    reinstated destroyed resources.
  - (b) `runs/race-chain-depthgpu2-yFQ9IKjL` and `depthgpu3-rQk3xa6Y` gave a broken picture (shrunken scene,
    streaks, missing HUD plates) and a false 25.4 fps:
    - the conversion shared and overwrote the engine's depth snapshot;
    - `texture_release` refused the colour results, so they leaked until "object table full (2048)", 14,410
      times;
    - 0 conversions succeeded.
- **GPU test** `libs/video/tests/test_vulkan_depth_as_color.c`, **71 checks**:
  - byte-exact results for 29 depths, including both neighbours of rounding halves;
  - the engine's next draw is intact;
  - the engine's snapshot is untouched by a conversion at another size;
  - 6,144 conversions do not grow the object table.
  - `test_vulkan_rp_merge` and `test_vulkan_res_scale` still pass.
- **Result** (`runs/race-chain-depthgpu5-GOPcLxZ6`):
  - 0 "object table full" and 0 refused releases.
  - ~1.9 conversions made per frame, 0 refused, and no depth stores to guest memory any more.
  - **Racing mean 26.9 fps** (20–40 s; was 22.4), intro ~50 fps.
  - The picture is correct (agent check of `last_live.ppm`); no errors.
- **Proposal, not done:** default on after the user's on-screen check, looking especially at dust, smoke and
  water edges.

### Performance iteration 9 (2026-11-29): range remap for indexed draws, CPU saved but no frame-rate gain

- **Profile with all defaults** (`runs/race-chain-perfdefaults-xOeqfQBM`): racing 27.2 fps. Shares of the RSX
  thread:

  | Stage | Share |
  |---|---|
  | Vertex path: fetch 13.2 %, remap 9.3 %, decode element, topology indices, plan | ~31 % |
  | `decode_texel` and texture hashes | ~14 % |
  | FIFO and dispatch | ~12 % |

- **Opt-in `PS3RECOMP_VTX_RANGE_REMAP=1`** (`rsx_vertex_compact.c`, `rsx_vertex_remap_range`):
  - An indexed draw whose references share one base index, and whose vertex range is strictly smaller than the
    reference count, is remapped by "vertex id − minimum" instead of hashing.
  - "Strictly smaller" matters: the engine reads unique == count as "not remapped, draw in order". The first
    version broke `test_rsx_draw_engine`'s "16-bit restart off" case, which was caught before measuring.
  - Test `libs/video/tests/test_vertex_range_remap.c`: 2,011 checks, including that case and 2,000 random lists.
  - Vertex tests, the engine suite (all modes) and frame chain pass with it off and on.
- **Result** (`runs/race-chain-rangeremap2-yXwc3lcf`; a run on the buggy build, `rangeremap-5rwk7sM7`, is
  discarded):
  - `rsx_vertex_remap_build` fell from 9.3 % to 5.0 % of the RSX thread.
  - **Racing 27.1 fps** against 27.2, so no gain. The picture is correct; no errors.
  - Keep it opt-in. The RSX thread is no longer the only limit at ~27 fps.
- **Next:** stack samples while racing with all defaults, to see what each frame now waits on (main thread,
  SPU jobs, GPU, frame pacing).

### Performance iteration 10 (2026-11-29): colour copies inside the batch

- **Stack samples with all defaults** (`runs/race-chain-stacks27-BfL1omXZ`, racing ~25–28 fps):
  - The RSX thread is busy in 34/38 samples, so it is the limit. The main thread is busy in 18/38.
  - RSX samples: vertex fetch and remap 11; GPU waits 6, of which 4 are batch flushes and 2 are
    `vk_eng_color_copy` → `vk_begin` → submit-and-wait; surface readbacks for reinterpreted reads
    (`rsx_draw_engine_guest_read`) 2; pipeline lookup 2.
- **Opt-in `PS3RECOMP_VK_BATCH_COLOR_COPY=1`** (`rsx_vulkan_backend.c`, `vk_eng_color_copy`):
  - The colour snapshot joins the open batch behind a full barrier, as the depth snapshot does, instead of
    flushing and waiting twice.
  - GPU test `libs/video/tests/test_vulkan_batch_copy.c`: 7 checks. No submission for the copy; later clears and
    draws do not leak in; a draw in an open merged pass is included.
  - The rp merge, depth-as-colour and res-scale GPU tests pass.
- **Result** (`runs/race-chain-batchcopy-VOFzazjB`):
  - Racing 27.5 fps against 27.1–27.2, within noise; intro ~48–50.
  - The picture is correct; no errors.
- **Two small savings in a row without a measurable gain** (range remap, batched copy). Next: measure both
  together.
- **Combined** (`runs/race-chain-combo-AtHILlEt`, `PS3RECOMP_VK_BATCH_COLOR_COPY=1 PS3RECOMP_VTX_RANGE_REMAP=1`):
  - **Racing 28.4 fps** against 27.1–27.5 in the last three runs, about +1 fps; intro ~48–50.
  - The picture is correct; no errors.
  - Proposed as runner defaults after the user's on-screen check.
- **Where 30 fps stands:** the RSX thread is the limit, and the cheap waits and repeated scans are gone. What
  remains is spread across vertex fetch and conversion, CPU texture decode of ~3 changing textures per frame,
  FIFO dispatch, and batch flushes that wait for the GPU. The next steps are larger:
  - (a) Asynchronous batch flushes: double-buffered rings and command buffers; wait only on reuse.
  - (b) Fetch vertices straight into the batch ring, saving one copy.
  - (c) Decode the changing textures on the GPU, or only their changed part.
  - (d) A separate GPU-submission thread.

### Performance iteration 11 (2026-11-29): asynchronous batch flushes

- **Opt-in `PS3RECOMP_VK_ASYNC_FLUSH=1`** (`rsx_vulkan_backend.c`, `s_af`, `vk_af_submit_swap`, `vk_af_drain`,
  `vk_begin_batch`):
  - A full draw batch is submitted without waiting. A second command buffer, fence, ring set and descriptor
    pool take over, and a flush waits only when the set it switches to is still busy.
  - Synchronous paths drain first, keeping their old guarantee: `vk_begin` (readbacks, uploads, waiting copies),
    the image and buffer destroy helpers, the engine's `submit_and_wait`, and the present.
  - The six batched recorders use `vk_begin_batch`, which does not drain.
  - GPU ordering is unchanged: each batch starts with a full barrier, which orders it after earlier submissions
    on the queue.
- **GPU test** `libs/video/tests/test_vulkan_async_flush.c`: 5 checks, with `VK_DRAW_BATCH_MAX=4`, about 20 async
  flushes.
  - 48 strips over alternating targets keep their colours.
  - A readback right after sees everything.
  - Releasing a target an in-flight batch drew into drains first; the other target is intact.
  - The rp merge, batched copy, depth-as-colour and res-scale GPU tests pass.
- **Result** (`runs/race-chain-asyncflush-revT4zwc`):
  - **Racing 29.6 fps** (20–40 s mean; defaults 27.2); intro 50–54 fps.
  - The picture is correct; no errors.
- **All three opt-ins together** (`runs/race-chain-combo3-EXdpAwRz`, `PS3RECOMP_VK_ASYNC_FLUSH=1
  PS3RECOMP_VTX_RANGE_REMAP=1 PS3RECOMP_VK_BATCH_COLOR_COPY=1`):
  - **Racing 31.0 fps** mean (20–40 s), lowest sample 27.0; intro 51–55 fps.
  - The picture is correct; no errors.
  - **Stage A's goal (≥ 30 fps racing, headless) is reached on average.**
  - Proposed as runner defaults after the user's on-screen check.

### Stage B, first analysis (2026-11-30, from logs and the executable; no run)

- **Flip settings:** the game calls `SetFlipMode(mode=2)`, then `mode=1` (`CELL_GCM_DISPLAY_VSYNC`), and
  `SetVBlankHandler(opd=0x0108C588)`. There is no `SetSecondVFrequency`.
- **The vblank handler** (OPD → code `0x00522448`, toc `0x010AFBE4`; summary, not a listing):
  - It increments a counter at `[*(toc−0x6A54)]+4` and compares it with a target at `*(*(toc−0x6A38))`.
  - It returns until the counter reaches the target. Then it toggles a flag in a 72-byte-stride per-frame table
    (`*(toc−0x6A40)`), a "next frame may proceed" signal.
- **The target** is at `0x011478BC` and its initial value in the executable is **1**, so it fires every vblank.
  The intro already runs at 50–55 fps headless.
- **Inference (unverified):** the game is not hard-capped at 30 fps. Racing at ~31 fps is load-limited, and
  stage B is mostly more throughput work.
- **To verify first:** whether `0x011478BC` changes at runtime (a PPU write watch), and how the game advances
  game time (per vblank count or a measured delta), before any change to pacing.

### All tracks, headless (2026-11-30, `runs/levels-20261130-0638-yf06`, `tools/level_test.sh 16` with 0029–0031 on)

| TRACK | Track (from the settings screen) | Loading | Racing mean / min fps | Errors |
|---|---|---|---|---|
| 0 | Kanaloa Bay | 11 s | 32.0 / 30.6 | 0 |
| 1 | Sugar Rush | 9 s | 30.5 / 26.8 | 0 |
| 2 | Mudslide | 9 s | 29.6 / 27.2 | 0 |
| 3 | Cascade Falls | 8 s | 28.5 / 26.4 | 0 |
| 4 | Beachcomber | 10 s | 31.2 / 28.9 | 0 |
| 5 | Colossus Canyon | 10 s | 30.3 / 26.9 | 0 |
| 6 | Caldera Ridge | 8 s | 41.8 / 36.1 | 0 |
| 7 | Badlands | 16 s | 41.9 / 37.5 | 0 |
| 8 | The Edge | 9 s | 38.1 / 34.7 | 0 |
| 9 | Paradise Beach | 9 s | 38.9 / 36.6 | 0 |
| 10 | The Rift | 10 s | 31.8 / 28.6 | 0 |
| 11 | Scorched | 8 s | 36.0 / 26.9 | 0 |
| 12 | Razorback | 9 s | 32.1 / 25.8 | 0 |
| 13 | Rain God Spires | 7 s | 39.6 / 37.0 | 0 |
| 14 | Wildfire | 9 s | 32.5 / 30.4 | 0 |
| 15 | (no selection screenshot) | 9 s | 30.5 / 24.4 | 0 |

- 16 distinct runs; 15 tracks are confirmed by their settings screen, and all race frames render.
- The volcanic tracks (Caldera Ridge, Badlands) look grey. That is plausibly their art, not yet compared with
  RPCS3.
- The slowest tracks are the jungle and mud ones (Cascade Falls 28.5, Mudslide 29.6); the fastest are the
  volcanic and open ones (~39–42).

### Stage B, iteration 1 (2026-11-30): the race's frame pacing is not the limit

- **Write watch** (`runs/race-chain-vbtarget-KLTXrNhZ`, `PPU_WWATCH=0x011478BC`):
  - The main loop (`0x005226A8`) stores **2** into the vblank target in a race (62 writes in the run): two vblanks
    per frame, so a 30 fps design.
  - The value is copied each frame from a field (+0x18) of the current game state, so it is per mode, not
    adaptive. The executable's initial value 1 is presumably the menus' and intro's; they run at 50+ fps.
- **Opt-in `PS3RECOMP_MSPR_VBLANK_TARGET=n`** (`port/mspr_pacing.h`, hooked before `cellGcmTickVBlank` in
  `frame_clock`): overrides the target. Test `port/tests/test_mspr_pacing.cpp`: 5 checks.
- **Game-speed check:** `tools/race_capture.sh` saves `window_start.ppm` and `window_end.ppm` at the ends of the
  20 s racing window. Comparing their HUD race timers with wall time:

  | Run | Racing fps (mean / min) | HUD timer over 20 s wall |
  |---|---|---|
  | Game's target 2 (`runs/race-chain-vbt2b-JJ4julvh`) | 31.8 / 30.0 | 06.33 → 27.46 (21.1 s) |
  | Forced target 1 (`runs/race-chain-vbt1b-dAYmY2t1`) | 32.6 / 29.6 | 04.86 → 25.73 (20.9 s) |

  - The window is measured in whole seconds, so both timers run at real time.
  - Both pictures are correct; no errors.
- **Conclusion:** at ~32 fps the race is load-limited. The game's 2-vblank pacing is not binding (our 60 Hz tick
  catches up in bursts, so racing already exceeds 30), and lifting it gains nothing yet. The override stays
  useful for later, once a frame takes under 16.7 ms.
- **Pitfall recorded:** the Bash tool runs zsh. An unquoted `$OPT` holding several `VAR=value` words is not split,
  so `env` gets one assignment and the rest are silently lost. The first pair of runs
  (`runs/race-chain-vbt2-4wcxZ8e4`, `runs/race-chain-vbt1-FVPItRqF`) is invalid for that reason. Use `${=OPT}`
  or literal arguments.

### Stage B, iteration 2 (2026-11-30): batched CMP32 vertex decode, no measurable gain

- **Stack samples with 0029–0031** (`runs/race-chain-stacksB-JzD3AAHQ`):
  - The RSX thread is busy in 34/39 samples.
  - Vertex work ~14 samples: the per-element slow path `rsx_vertex_decode_element` for CMP32 (3), `fetch_many`
    (4), plan prepare and init (5), remap (2).
  - `decode_texel` 3.
- **Opt-in `PS3RECOMP_VTX_CMP_FAST=1`** (`rsx_vertex_compact.c`, `rsx_vertex_cmp32_decode`): CMP32 (11:11:10
  packed normals) is decoded in the batched stable-range loop instead of per element.
  - Test `libs/video/tests/test_vertex_cmp_fast.c`: 6 checks; 4,096 words including all sign edges, bit-for-bit
    equal to the slow path for sizes 3 and 4.
  - Vertex suites and the engine suite pass with it off and on.
  - The first version did not compile (commas in a macro argument). Stale test binaries had looked like passes, so
    every test was rebuilt from scratch and rerun.
- **Result** (`runs/levels-20261130-0744-C1fF`, with 0029–0031):

  | Track | Racing fps (mean / min) | Baseline |
  |---|---|---|
  | Kanaloa Bay | 32.2 / 28.9 | 32.0 |
  | Mudslide | 31.2 / 26.4 | 29.6 |
  | Cascade Falls | 28.3 / 25.5 | 28.5 |

  - Within noise; no errors. Keep it opt-in.
  - Sugar Rush did not race: the menu script stalled on the opponent screen (a lost Cross press), with no crash
    or core dump. It raced fine in the all-track run, so this is a menu drift.
- **Two stage B iterations in a row without a measurable gain.**

### Stage B, iteration 3 (2026-11-30): the small targets are used up

- The stack samples put fetch plan setup at 5/39, but the profile (`runs/race-chain-perfdefaults-xOeqfQBM`)
  shows `rsx_vertex_fetch_plan_prepare` at 0.24 % and `_init` at 0.10 % of all samples, about 1–2 % of the RSX
  thread. That was sampling noise; no memo built.
- The RSX thread's remaining cost is a long tail: `fetch_many` ~13 %, `decode_texel` ~9 %, remap ~5 % (with
  0029), FIFO, dispatch, `sink_end` and pipeline lookup a few % each. No single item is measurable through race
  noise (about ±1 fps).
- **Larger options for beyond ~32 fps, each its own project:**
  - (1) **Vertex data cache:** keep converted vertex data on the GPU across frames for unchanged guest buffers
    (static meshes are re-fetched and re-uploaded every frame). It needs a content check: a sparse hash every
    frame and a full one on change, like the texture cache. Biggest expected gain, and some risk with
    SPU-written vertex data.
  - (2) **Parallel vertex fetch:** split each batch's vertex conversion across worker threads, keeping command
    order on the RSX thread.
  - (3) **GPU texture decode** for the ~3 textures that change every frame: identify them first.
  - (4) **Frame pacing with the override (`PS3RECOMP_MSPR_VBLANK_TARGET=1`):** only useful once frames take
    under 16.7 ms.
- Loop stopped after stage B iterations 1–3 (two without a measurable gain, then no measurable target left) for
  the user's choice.

### 2026-12-01 stage C1 step 1: how much vertex data repeats between frames
- Diagnostic `RSX_ENGINE_VTX_STATS=1` (toolkit `libs/video/rsx_vertex_repeat.h`, engine `dc_fetch`; test
  `test_vertex_repeat.c`, 21 checks; engine suite passes with it on and off). Never changes rendering. Each fetched draw
  gets a source key (layout, enabled array descriptors, base offset, inline length, reference list) and a hash of its
  converted vertices, compared with the previous frame.
- Observation (`runs/levels-20261201-0649-1F3I`, tracks 0–3 with 0029–0031, racing, 150-frame windows):

  | track | draws/frame | MB/frame | fetch ms/frame | repeat draws | repeat bytes | repeat ms | changed | new bytes |
  |---|---|---|---|---|---|---|---|---|
  | 0 Kanaloa Bay | 3100–4200 | 22–28 | 5.4–6.8 | 88–91 % | 78–86 % | 4.3–6.0 | 0 % | 14–22 % |
  | 1 Sugar Rush | 2800–3800 | 23–27 | 5.8–6.9 | 98–99 % | 82–86 % | 4.6–5.8 | 0 % | 14–18 % |
  | 2 Mudslide | 3200–5900 | 27–42 | 5.7–8.7 | 68–79 % | 48–63 % | 3.6–6.3 | 0 % | 37–52 % |
  | 3 Cascade Falls | 3900–4600 | 20–26 | 5.0–6.3 | 97–99 % | 79–85 % | 3.9–5.5 | 0 % | 15–21 % |

- Observation: no draw ever kept its source key with different content ("changed" 0 % everywhere). Data the game
  rewrites per frame (the "new" share: likely skinned or particle data written to fresh ring addresses) arrives under a
  new key. Racing fps with the diagnostic's hashing: 27.1–29.2, 0 errors, picture correct (`sheet.png`).
- Conclusion: the C1 gate (≥ 30 % repeating bytes) passes clearly. A cache would save ~4–6 ms of CPU fetch per frame on
  the RSX thread (of a ~31 ms frame) plus the upload of ~15–25 MB/frame once hits stay on the GPU (step 3).
- Unknown: the cost of validating a hit. "changed" 0 % says in-place rewrites are rare, but a cache must still check the
  source bytes; hashing the source arrays (compact formats, smaller than the float4 output) must stay well below the fetch.

### 2026-12-01 stage C1 step 2: the vertex cache (opt-in `PS3RECOMP_VTX_CACHE=1`)
- Toolkit: `libs/video/rsx_vertex_cache.h` (header-only; key = how the draw reads: layout mask/stride, each slot's
  descriptor, default and stable_first, base offset, divider mask, inline stride, reference list; source hash = 4-lane
  multiply hash over the union of the enabled attributes' stable ranges; entry- and byte-bounded LRU,
  `PS3RECOMP_VTX_CACHE_MB` default 256). Engine `dc_fetch` looks up after `rsx_vertex_fetch_plan_prepare`; a hit points
  the draw at the cached bytes (`dc.draw_verts`; `vk_eng_draw` copies them into its ring at once), a miss fetches and
  inserts. Draws with an attribute resolved per vertex (no stable range) are not cached.
- Test `test_vertex_cache.c`, 38 checks: hit/miss/stale/LRU/byte bound/refusal; range union hashing; coverage over 400
  random fetch plans (every type, stride, divider, inline): no byte outside the hashed ranges changes the output, every
  byte inside changes the source hash. Also passes with CMP_FAST and RANGE_REMAP. Engine suite passes cache on and off.
- Observation (`runs/levels-20261201-0704-plZt`, with 0029–0031): racing 32.8 / 32.5 / 31.2 / 27.9 fps vs baseline
  32.2 / – / 31.2 / 28.3 (`runs/levels-20261130-0744-C1fF`): within noise. 0 errors, pictures correct. Hits ~99 %
  (2400–4000 draws, 18–25 MB a frame), stale 4–28 a frame, the 256 MB budget fills and evicts 20–40 entries a frame.
- Observation (perf, Kanaloa Bay, RSX thread, same 20 s window): the RSX thread has ~66.6K samples in both runs
  (saturated). `rsx_vertex_fetch_many` 11.3K → 0; `rsx_vcache_hash` 4.7K; `[unknown]` 15.2K → 19.2K; `sink_end`
  2.9K → 4.1K. Net saving ~2.5K samples (~4 %) — too small to show in fps.
- Hypothesis: `[unknown]` is mostly the copy into the Vulkan ring (libc memcpy / driver), now reading cache entries
  that are cold in the CPU cache instead of `dc.verts` just written. A hit only pays off if it also skips that copy:
  C1 step 3, GPU-resident entries.
- Observation (game speed, HUD timer over the 20 s wall window): +21.2 / +21.1 / +20.2 / +17.2 s with the cache;
  baseline Cascade Falls +18.2 s, Kanaloa Bay +21.2 s. Same as without the cache. Cascade Falls (~28 fps) runs slower
  than real time: the game appears to advance a fixed step per frame below 30 fps. (The wall window is whole seconds.)

### 2026-12-01 stage C1 step 3: GPU-resident vertex cache (arena mode, default under `PS3RECOMP_VTX_CACHE=1`)
- Toolkit: backend call `rsx_draw_backend.vertex_arena` (optional; Vulkan `vk_eng_vertex_arena`: one coherent host
  buffer with vertex usage, the cache size). `vk_eng_draw` binds it at an offset when the vertices lie inside it,
  batched and unbatched, instead of copying into a ring. The cache (`rsx_vertex_cache.h` arena mode) stores entries in
  8 segments; a full segment moves on to the least recently used one, drops its entries and runs `submit_and_wait`
  first if it was ever used. Misses are drawn from their new arena copy too. `PS3RECOMP_VTX_CACHE_ARENA=0` keeps step 2.
- Tests: `test_vertex_cache.c` 53 checks (arena: placement, LRU segment choice, drain before reuse only, no live entry
  over rewritten bytes); GPU `test_vulkan_vertex_arena` 8 checks batched and unbatched (arena draws match copied draws,
  indexed; bytes rewritten after submit_and_wait leave earlier draws intact; release). Engine and other GPU suites pass.
- Observation: racing 34.2 / 34.1 / 32.4 / 28.2 fps (`runs/levels-20261201-0720-LDz0`) and on repeat 34.0 / 34.0 /
  32.5 / 29.3 (`runs/levels-20261201-0734-8cjJ`), vs heap mode 32.8 / 32.5 / 31.2 / 27.9 and baseline 32.2 / – / 31.2 /
  28.3. Four-track mean ~32.4 vs ~31.1: +1.3 fps, repeated. 0 errors, pictures correct. Segments recycle ~0.03–0.09 a
  frame (one drain every ~11–30 frames); the arena holds ~100–130 MB.
- Observation (perf, Kanaloa Bay RSX thread): `[unknown]` 19.2K → 14.7K samples (the ring copy is gone);
  `rsx_vcache_hash` 4.9K (~7.6 % of the thread) is now the cache's main cost.
- `tools/race_capture.sh` now also writes "window frames: X s wall between their writes" (the two frames' own write
  times, `cp -p`; the copied live.ppm is rewritten only every 30 frames, so the whole-second "window:" line can be off by
  ~1 s). Caution: editing the script while a capture runs breaks that capture (bash reads scripts as it goes).
- **Observation (game speed, exact window):** HUD timer / wall = 21.76/20.31 = 1.07 (34 fps), 21.50/20.33 = 1.06 (34),
  20.70/20.23 = 1.02 (32.5), 18.83/20.66 = 0.91 (29.3) (`runs/levels-20261201-0734-8cjJ`). Game time follows the frame
  rate: roughly fps/31.8. The cache does not change game logic; it only moves the frame rate. So above ~32 fps the race
  runs too fast and below it too slow: the game's own pacing (vblank target 2) is not holding frames at 30.
- Hypothesis: our vblank clock (`frame_clock`, every 16 ms = 62.5 Hz, not 59.94) and the way the game waits for its
  second vblank (`0x011478BC` target 2; handler 0x00522448) let frames run ahead, while the game advances a fixed step per
  frame. Unknown: what the game uses for its time step.

### 2026-12-01 stage C iteration 4: why race time followed the frame rate, and correct pacing (opt-ins)
- **How the game paces (lifted code):** each frame the main loop (`0x005226A8`) writes NV406E SEMAPHORE_OFFSET 0x480
  and SEMAPHORE_ACQUIRE into the RSX command stream (`func_00735960` method 0x64, `func_007359D0` method 0x68) and then
  resets the vblank counter. The vblank handler (`0x00522448`) counts handler calls and, at the target (2 in races),
  writes the release value into the semaphore. So the GPU, not the CPU, holds each frame for two vblanks, and game time
  advances per frame.
- **Why it ran free:** (1) our FIFO walker treats SEMAPHORE_ACQUIRE as a no-op unless `GCM_SEMA_ACQUIRE=1` (existing
  toolkit option, off by default); (2) vblank ticks that fire close together (frame_clock catching up after a long
  drain) merged into one handler call: racing, 62.5 ticks/s gave ~35 handler calls/s (`runs/race-chain-pacing-rate-d4EpdhjI`,
  new diagnostic `PS3RECOMP_GCM_RATE_STATS=1`); (3) frame_clock ticked every 16 ms (62.5 Hz).
- **New opt-ins:** `PS3RECOMP_GCM_VBLANK_EACH=1` (toolkit `gcm_vblank_each.h`, `cellGcmSys.c`: one handler call per
  tick owed, at most 8 a pump; test `test_gcm_vblank_each.c` 47 checks; GCM flip-pacing/status/stream/handler-thread
  tests pass, the last also with the option on). `PS3RECOMP_VBLANK_EXACT=1` (port `vblank_clock.h`, `frame_clock`:
  60000/1001 Hz on a nanosecond clock, catch-up bound 240 then resync; test `port/tests/test_vblank_clock.cpp` 8 checks).
- **Observation, acquire + each (62.5 Hz clock)** (`runs/race-chain-pacing-sema-gR5Vhkvn`): handler calls = ticks,
  flips 31.2/s, racing 31.2 fps; race timer 21.00 s over 20.27 s wall = 1.036 ≈ 62.5/60. So game time = vblanks/60.
- **Observation, acquire + each + exact** (`runs/levels-20261201-0758-iUUU`, with the cache and 0029–0031): ticks
  59.9–60.0/s, handler calls equal, flips 30.0/s; racing 29.9 fps (min 29.0); race timer exactly 20.00 s over
  20.07–20.12 s wall (0.997 ≈ 59.94/60). Game speed correct. One acquire gave up after 100 ms (offset 0x480, during
  loading). Caveat: only TRACK=0 is a valid track there: the intro and menus now run at real speed, so the menu script's
  presses landed early (TRACK=1 and 3 raced Kanaloa Bay, TRACK=2 stopped on the Mudslide settings screen).
  `tools/race_capture.sh` now takes `MENU_SCALE=<percent>` to stretch the press times.
- Consequence for measuring: with correct pacing racing is capped at 30 fps by design, so racing fps no longer shows
  throughput. Toward 60 fps the benchmark becomes pacing + `PS3RECOMP_MSPR_VBLANK_TARGET=1` (one vblank a frame, cap
  59.94), and the game-speed check tells whether the game derives its step from the vblanks counted.

### 2026-12-01 stage C iteration 5: pacing with the vblank target forced to 1 — no
- Run `runs/levels-20261201-1943-LhBs` (pacing set + `PS3RECOMP_MSPR_VBLANK_TARGET=1` + cache + 0029–0031,
  `MENU_SCALE=130`: all four tracks now selected correctly, pictures correct, 0 errors).
- Observation: racing 26.2 / 17.6 / 24.3 / 21.4 fps (flips 18–24/s at the end of the window), 1–6 acquires gave up
  after 100 ms per track. Race timer over the exact window: 17.87/19.17 = 0.93, 11.97/20.49 = 0.58, 15.60/19.73 = 0.79,
  ~14.6/19.76 = 0.74 — for tracks 1–3 that is flips/30 (0.62 / 0.80 / 0.75).
- Conclusion: in a race the game advances a fixed 1/30 s per frame, not per vblank counted. With correct pacing the
  race is a 30 fps design; a 60 fps race needs the game's own time step halved as well (a patch to game behaviour, with
  physics and AI risk), not only a lower vblank target. Forcing target 1 also slows frames (CPU and GPU serialise on
  the one-vblank gate). Stage B iteration 1's "real-time speed at target 1" held only because fps stayed ~32.
- Measuring from now on: throughput with the unpaced benchmark (as in iterations 1–3); correctness (speed, picture) with
  the paced set and `MENU_SCALE=130`.

### 2026-12-01: pacing set made the runner default (the user agreed)
- `port/main.cpp` sets `GCM_SEMA_ACQUIRE=1`, `GCM_SEMA_ACQUIRE_MS=100`, `PS3RECOMP_GCM_VBLANK_EACH=1`,
  `PS3RECOMP_VBLANK_EXACT=1` unless set (each off with =0). Not committed.
- Verification run `runs/levels-20261201-2003-nj9D` (defaults only for pacing, `MENU_SCALE=130`, cache + 0029–0031): all four
  tracks selected correctly, pictures correct, 0 errors, no acquire gave up, vblanks 60/s = handler calls. But racing
  18.6–23.4 fps and the race timer at ~flips/30 (0.61 / 0.64 / 0.77). **Invalid as a benchmark:** another game
  (`rs2client.exe` under Wine) and Chrome were using the CPU (load ~4); the port got ~30 % fewer CPU samples than the
  iteration 4 run (251K vs 357K, RSX thread 41K vs 58K). Rerun on an idle machine.
- Observation that stands: below 30 fps a paced race slows down in proportion (fixed 1/30 s step a frame), as on the
  console. So the dips below 30 now show as slow motion, not as a faster clock: throughput work on the dips matters.
- **Rerun on an idle machine** (`runs/levels-20261201-2049-gUyp`, same settings): racing 29.6 / 29.9 / 24.6 / 25.6 fps
  (min 23.7 / 28.8 / 12.8 / 22.0), 0 errors, no acquire gave up, pictures and track selection correct. Race timer over
  the exact window: 20.00/20.33 (0.98), 19.97/20.07 (0.995), 16.87/20.75 (0.81), 16.80/19.88 (0.85). Kanaloa Bay and
  Sugar Rush keep real time at 30 fps; Mudslide and Cascade Falls dip below 30 and slow down in proportion. The pacing
  defaults are confirmed; the dips are the next throughput target.
- Exported as patches 0032 (vertex cache, arena, repeat diagnostic, CMP32 fast path; opt-in) and 0033 (one vblank
  handler call per tick, GCM rate diagnostic), built and tested on a clean ps3recomp + 0013–0033 tree (engine suite with
  the cache off and on, 53 + 21 + 6 + 47 checks, GCM flip and handler-thread tests, GPU arena 8 batched and unbatched,
  async flush 5). Not exported: the older frame-chain capture, TEX_STATS, bind memo, font trace and the new
  `RSX_ENGINE_TEX_CHANGED` diagnostic (untested).

### 2026-12-01 night, stage D1 step 1: which texture the CPU decodes every frame
- Diagnostic `RSX_ENGINE_TEX_CHANGED=1` (toolkit `rsx_draw_engine.c`, uncommitted; engine suite passes on and off):
  every 300 frames the textures re-uploaded because their bytes changed, with format, size and whether a colour/depth
  target lies there (`runs/race-chain-texchg2-g8dWmhff`, `runs/race-chain-texchg3-BbfpzfB0`, unpaced, Mudslide / Cascade
  Falls).
- Observation: ~1 change a frame, essentially all one texture: `0x01650000` (scene MRT target B, an RGBA8 colour target,
  2560x720) read as format 0xBF = Y16_X16_FLOAT, linear, at sizes 2308x649 .. 2558x719 (a top-left region at the
  target's pitch). The engine cannot sample the host image as that format, so each time it stored the 7 MB target into
  guest memory (`eng_surface_to_guest`: a GPU wait and a readback) and decoded it on the CPU. Everything else hits the
  cache (4400-11900 binds a frame).
- Fix (opt-in `PS3RECOMP_ENG_COLOR_REINTERPRET=1`): new backend call `color_reinterpret` (Vulkan: one full-region draw;
  guest bytes are A,R,G,B, so resource 0 = half(A<<8|R), resource 1 = half(G<<8|B), into RGBA16F because R16G16F is not
  a colour-target format), cached per surface version, bound through `surface_view` with the guest crossbar; any other
  case keeps the guest path. GPU test `test_vulkan_color_reinterpret` 10 checks batched and unbatched: bit-exact for
  random bytes and specials (1.0, -2.0, max, +-inf, smallest normal, subnormal, +-0), NaN stays NaN. Other GPU tests and
  the engine suite (on and off) pass.
- Observation (`runs/levels-20261201-2114-oCUn`, unpaced, cache + 0029–0031 + reinterpret): racing 35.9 / 35.6 / 31.6 /
  28.7 fps vs 34.0–34.2 / 34.0–34.1 / 32.4–32.5 / 28.2–29.3 without it: Kanaloa Bay and Sugar Rush +1.7, the dip tracks
  unchanged; mean +0.5 (below the 2 fps rule; keep opt-in). The 0xBF texture is gone from the changed list; pictures
  correct, 0 errors.
- Observation (perf, Cascade Falls, same run): the RSX thread is saturated (50.5K samples; `decode_texel` gone; top:
  `[unknown]` 11.8K, `rsx_vcache_hash` 4.1K, FIFO walk 3.8K, `sink_end` 3.4K, remap 3.1K) **and so are six SPU threads**
  (~49K each), each spending ~22 % in `pthread_rwlock_rdlock/unlock` (~11K) next to the game's job code and `mfc_for`.
  `mfc_for` takes the MFC registry read lock on every channel access; the toolkit already has the opt-in thread-local
  lookup cache `SPU_MFC_LOOKUP_CACHE=1` (tools/test_spu_mfc_lookup_cache.py: 100683 passed; 0 read locks for 100000
  established lookups). Next: measure it.
- **Observation (`runs/levels-20261201-2126-Pa00`, unpaced, + `SPU_MFC_LOOKUP_CACHE=1`): racing 41.8 / 41.4 / 38.0 / 37.5
  fps (min 38.2 / 39.1 / 36.4 / 34.8)**, vs 35.9 / 35.6 / 31.6 / 28.7 without it: +6 to +9 fps, all four tracks above 30
  even at their minimum. The SPU threads' profile no longer shows the rwlock (Cascade Falls: job code on top). Pictures
  correct, 0 errors. The registry read lock in `mfc_for` on every SPU channel access was the dip tracks' limiter. Next:
  the paced check (real-time race clock at 30 fps on all four).
- **Paced check (`runs/levels-20261201-2137-qh6Y`, defaults + `MENU_SCALE=130` + all opt-ins incl. `SPU_MFC_LOOKUP_CACHE=1`):**
  racing 29.9 / 30.0 / 28.9 / 29.9 fps; vblanks 60/s = handler calls, flips 30.0/s, no acquire gave up, 0 errors, pictures
  and tracks correct. Race timer / exact wall: 19.00/19.07 (0.996), 20.00/20.02 (0.999), 19.90/20.81 (0.956),
  19.00/19.10 (0.995). Mudslide's lower mean is one 2-second hitch (21.9 / 21.4 fps at race seconds 24–25), otherwise
  29.5–30.0: a one-off stall (unknown; a pipeline compile is a candidate), not sustained load.
- **D1 verdict:** the dips were the SPU threads' MFC registry read lock. With `SPU_MFC_LOOKUP_CACHE=1` every benchmark
  track holds 30 fps paced at real time, with headroom unpaced (37.5–41.8). Proposed default (the user decides after an
  on-screen check): `SPU_MFC_LOOKUP_CACHE=1`, together with the earlier opt-ins 0029–0032 and the colour reinterpret.
  Open: the one-off Mudslide hitch.

### 2026-12-01 night, stage D2 iteration 1: missing shadows near the camera
- RPCS3 (`runs/rpcs3-ref/race3.png`, `race5.png`) shows dark palm shadows on the sand and a shadow under the vehicle; the
  port shows neither.
- Frame chain `runs/race-chain-shadow0-OKcRhHpP` (Kanaloa Bay, paced, all opt-ins): pass 0 renders the shadow atlas, a
  Z24S8 depth target at `0x0A820000`, 1024x2048, as three cascades: clear + 221 draws under scissor 0,0 1024x704, clear +
  424 draws under 0,704 1024x672, clear + 409 draws under 0,1376 1024x672. The scene samples it as t13 (fmt 0xB0).
- Observation: in the snapshot the scene samples, cascades 0 and 1 are empty (all depth 1.0) and cascade 2 has casters
  (6 % of texels). Cause: the Vulkan backend has no `clear_color_rect` / `clear_depth_stencil_rect`, so the engine's
  scissored clears became whole-image clears (`vkCmdClear*Image`); each cascade's clear wiped the cascades before it.
- Fix (opt-in `PS3RECOMP_VK_RECT_CLEAR=1`): both rect clears via `vkCmdClearAttachments` inside a render pass whose
  render area is the rectangle (the draws' colour pass with the scratch depth; a new depth-only pass), scaled like a
  viewport and clipped. GPU test `test_vulkan_rect_clear` 10 checks batched and unbatched (three bands keep their
  clears, outside rows keep the whole clear, clipping, empty rect, colour rects). Other GPU tests pass, also with it on.
- Observation (`runs/race-chain-shadow1-T8krSjbA`, + `PS3RECOMP_VK_RECT_CLEAR=1`): casters in the three cascades 54 % /
  25 % / 6 % of texels (was 0 / 0 / 6 %); the near cascades now hold the palms, towers and bridge. The pre-race fly-by
  frame shows tower and palm shadows on the beach. 0 errors. Next: racing frames and fps (paced four tracks).
- **Paced four tracks with `PS3RECOMP_VK_RECT_CLEAR=1`** (`runs/levels-20261201-2159-qhlO`, + all opt-ins): racing 29.9 /
  30.0 / 29.9 / 29.7 fps, 0 errors, race timer 20.00/20.05, 20.00/20.02, 19.00/19.04, 19.93/20.23 (real time). Racing
  frames now show the bike's shadow and palm shadows on Kanaloa Bay's sand, and dappled tree shadows on Mudslide's
  grass (before/after against `runs/levels-20261201-2137-qh6Y`), as in the RPCS3 reference. **Shadows (D2 b) fixed;**
  proposed default after the user's on-screen check.
- **D2 (a) glow, verdict: deferred.** Pass 10 (`fp AE397AC498368494`) averages four samples of target B, squares the
  average and multiplies by 16·(1 − mask); the scene (`pipe 52`) writes target B = h0 · c20.x, linear (patch 0023's mask
  1). The x² decode suggests the console encodes target B with a gamma, but encoding it (mask F) dropped exposure to
  0.646 against RPCS3's ~2.49-equivalent brightness (`runs/race-chain-srgbmask-FvRZcqYf`). Changing it for bloom would
  break the confirmed exposure, and whether RPCS3 shows bloom here is unknown. Needs a matched RPCS3 frame with a bright
  sky or sun before any change.

### 2026-12-01 night, stage D4: all 16 tracks, paced, with every opt-in (incl. rect clear)
- `runs/levels-20261201-2214-kuUu` (`MENU_SCALE=130`, defaults + `PS3RECOMP_VK_RECT_CLEAR=1 PS3RECOMP_VK_ASYNC_FLUSH=1
  PS3RECOMP_VTX_RANGE_REMAP=1 PS3RECOMP_VK_BATCH_COLOR_COPY=1 PS3RECOMP_VTX_CACHE=1 PS3RECOMP_ENG_COLOR_REINTERPRET=1
  SPU_MFC_LOOKUP_CACHE=1`): all 16 runs race at 29.5–30.0 fps mean (min 25.6 on Mudslide, otherwise ≥ 28.5), 0 errors,
  exact windows 19.0–20.4 s; one acquire gave up after 100 ms (Mudslide). Every race frame looks right (agent check of
  all 16 rows): shadows on Mudslide's grass and track 5's planks, the volcanic tracks grey as before (their art; still
  not compared with RPCS3).

### 2026-12-01 night, stage D3: long session
- `runs/race-chain-longrun-RplX6CmX` (Mudslide, paced, all opt-ins incl. rect clear; the bot boosts and stays in lap 1):
  11.5 minutes of racing at 29.95–30.08 fps every 30 s, no crash, no hang, 0 errors, one acquire gave up after 100 ms.
  Race timer 11:25 at the end of 11.5 min of racing (real time).
- RSS (every 30 s): 125 MB at boot, 490 MB in menus, 669–705 MB as the race starts, then +4.4 MB/min to 749 MB
  (763 MB as perf flushed). The vertex cache holds 160–180 MB live in a 256 MB arena whose segments rotate, so its
  pages are touched for the first time over minutes. Hypothesis: the growth is the arena filling (bounded at 256 MB);
  being checked with the same run without the cache.
- Without the vertex cache (`runs/race-chain-longrun-nocache-5j8IBVia`): RSS 696 → 733 MB over 8.5 min of racing,
  +4.3 MB/min, the same as with it. So the growth is **not** the cache: something else grows ~260 MB/hour while racing
  (30.0 fps, 0 errors). The run's end-of-window frame came 209 s after the start (the capture script's perf control
  stalled, and the sampler skipped 3.5 min); the game's own FPS log stayed at 30 throughout. Next: which mapping grows
  (`/proc/<pid>/smaps` diff over 4 minutes).
- smaps diff over 4 minutes of racing (`runs/race-chain-leak-RsoXKz3N`, no vertex cache): +15.8 MB = main heap
  +6.7 MB and ~30 glibc per-thread malloc arenas +9.5 MB (a few hundred KB each). Small allocations on many threads,
  not one buffer. Next: allocation stacks with gperftools' heap profiler (installed: `libtcmalloc_and_profiler.so`
  via LD_PRELOAD; no pprof, so symbolized with addr2line).
- **Cause found (heap profile).** gperftools' heap profiler (`LD_PRELOAD=/usr/lib/libtcmalloc_and_profiler.so`,
  dumps every 3 min, `runs/race-chain-heapprof-aU7dWJ3k`; stacks symbolized with addr2line): +25 MB in use over 6 min,
  almost all from `spu_ch_wake`, reached from `spu_coh_notify_write` (PPU `stwcx` stores and SPU channel writes). Its
  `AcquireSRWLockExclusive`/`WakeAllConditionVariable` on `ctx->ch_wait_lock`/`ch_wait_cv` lazily `calloc` a pthread
  rwlock and condvar (win32_compat.h `ps3_lazy_obj`). Lifted SPU jobs run on stack-local contexts (`spu_lifted_job.h`)
  and policy contexts are memset for reuse, so every woken context lifetime leaked both (~176 bytes).
- Fix (opt-in `PS3RECOMP_SPU_CTX_FREE=1`; toolkit, uncommitted): `ps3_srw_free` / `ps3_cv_free` in win32_compat.h and
  `spu_ch_free_sync(ctx)` in spu_channels.c, called after `spu_coh_unregister` / `spu_mfc_release` wherever a context
  ends or is reset (two lifted-job paths, spurs_job.c, three spurs_policy.c sites). Test
  `runtime/platform/tests/test_win32_sync_free.c` 8 checks: 100000 freed lifetimes keep the heap flat, unfreed leak
  17.6 MB; fresh objects after a free work. SPU channel semantics (18) and MFC lookup cache (100683) pass with it on.
- **Verified** (`runs/race-chain-longrun-free-ceqFWmu8`, `PS3RECOMP_SPU_CTX_FREE=1`, no vertex cache): RSS 698 → 705 MB
  over 9 min of racing (was +37 MB over the same span), racing 29.2–30.0 fps, 0 errors, no acquire gave up. The leak is
  fixed; proposed default after the user's on-screen check.

### Morning summary, night of 2026-12-01 (stage D, autonomous, nothing committed)
- **Dips (D1) gone:** `SPU_MFC_LOOKUP_CACHE=1` (existing toolkit opt-in; the SPU threads spent ~22 % on the MFC registry
  read lock): unpaced 37.5–41.8 fps on the four benchmark tracks, paced 30 fps at real time.
  `PS3RECOMP_ENG_COLOR_REINTERPRET=1` (new): the scene target read as Y16_X16_FLOAT converted on the GPU instead of
  stored to guest memory and decoded on the CPU (+1.7 fps on light tracks).
- **Shadows (D2) fixed:** `PS3RECOMP_VK_RECT_CLEAR=1` (new): scissored clears no longer wipe the whole target, so the
  near shadow cascades survive; bike, palm and tree shadows visible. Glow deferred (needs RPCS3 evidence; would undo the
  confirmed exposure). Reflections and LOD not started (need matched RPCS3 frames).
- **All 16 tracks (D4):** 29.5–30.0 fps paced with every opt-in, 0 errors, pictures right.
- **Long session (D3):** 11.5 min at 30 fps, no crash or hang. A ~4 MB/min leak found (lazily allocated SPU channel-wait
  lock and condvar per job context) and fixed: `PS3RECOMP_SPU_CTX_FREE=1` (new).
- **Proposed new defaults after the user's on-screen check** (all tested here): `SPU_MFC_LOOKUP_CACHE=1`,
  `PS3RECOMP_VK_RECT_CLEAR=1`, `PS3RECOMP_SPU_CTX_FREE=1`, `PS3RECOMP_ENG_COLOR_REINTERPRET=1`, and the earlier
  `PS3RECOMP_VK_ASYNC_FLUSH=1 PS3RECOMP_VTX_RANGE_REMAP=1 PS3RECOMP_VK_BATCH_COLOR_COPY=1 PS3RECOMP_VTX_CACHE=1`.
- Open: a rare 2 s hitch on Mudslide (once ~22 fps; once one 100 ms acquire timeout); glow, reflections, LOD vs RPCS3.

### Game controller (2026-12-02)
- **Existing:** `cellPad.c` has an SDL2 game-controller backend: all buttons and both sticks, L2/R2 from the trigger
  axes (digital past 3000/32767, pressure 0-255), hot-plug, rumble, face buttons by position. All five pad tests pass.
- **The game's modes:** a headless run (`runs/race-chain-padmodes-Tuld7reZ`) logs `SetPressMode(port 0) -> on` (new
  log line) and `SetSensorMode(port 0) -> on`: it reads button pressure and the SIXAXIS block (at-rest values).
- **Bug fixed (patch 0036):** the pressure promotion for injected input (a set digital bit with pressure < 255 gives
  255) also overwrote a controller's real trigger pressure, so any trigger past the threshold read 255: throttle and
  brake on the triggers were all or nothing. Now only a pressure of 0 is promoted (keyboard, PAD_FILE, PAD_SCRIPT
  unchanged; their tests pass).
- **New test:** `libs/input/tests/test_pad_sdl_virtual.c`, 28 checks through the real SDL2 layer with a virtual
  controller (`SDL_JoystickAttachVirtualEx`): rest values, half R2 = 127, light L2 = 31, stick extremes, A = Cross,
  B = Circle, RB = R1, D-pad, Start, unplug. Without the fix it fails the two analog checks. Note: a virtual trigger
  axis spans -32768..32767 (released = -32768).
- **Host:** no real pad test possible yet: the running kernel 7.3.5-2 has no module directory (7.3.7-1 installed),
  so neither `xpad` nor `uinput` can load. After a reboot, expect `[cellPad] SDL controller connected ...`.
