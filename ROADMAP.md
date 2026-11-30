# Roadmap

What is planned for the MotorStorm: Pacific Rift port, roughly in order. The current state of each area is in the
status table in the [README](README.md); the evidence and working log are in [NOTES.md](NOTES.md). Rendering fixes go
into `patches/` as changes against ps3recomp, with a regression test each.

## Rendering
0. **Match RPCS3's picture (in progress).** Brightness and sky (patch 0023) and the HUD size (patch 0024) are done;
   next shadows, reflections, model detail and the glow (bloom), which is still missing.
1. **Higher resolutions, follow-ups.** Decide whether 2× becomes the default; scale point sprites and line widths;
   check 3× and 4× on screen.
2. **Other tracks, vehicles, weather and time of day.** So far only Kanaloa Bay in daylight has been checked.
   Night and rain stress lighting, fog and post-processing differently.
3. **Split screen.** Two viewports, with scissors and post-processing per view.
4. **Texture detail.** Check the remaining texture paths (mip uploads, detail and normal maps) once higher
   resolutions are in.

## Performance and stability
5. **Performance (in progress).** Racing now runs at ~27 fps headless (was ~3). Next: a steady 30 fps
   (non-blocking GPU flushes, texture-bind submits, readbacks), then 60 fps, which needs the game's own 30 fps cap
   lifted.
6. **Long sessions.** A full race and several races in a row without crashes, hangs or growing memory.

## Gameplay (needs testing on screen)
7. **A full race to the finish:** driving, physics, AI opponents.
8. **Game controller** support and button mapping.
9. **Festival (career) mode** progression, and trophies.

## Done
- Wayland window, menu text, keyboard input and save data.
- Audio output.
- Race exposure (the nearly white picture), patch 0015.
- Motion blur (the grainy background), patch 0016.
- The dark strip at the right edge, patch 0017.
- Exhaust, dust and smoke particles (black boxes), patch 0018.
- Texture sharpness: the game's LOD bias and 16× anisotropic filtering, patch 0019.
- Race loading time: about 10 s instead of about 100 s (real `sys_lwcond` wake-ups), patch 0020.
- Quitting (closing the window) no longer hangs, patch 0021.
- Higher resolutions: `PS3RECOMP_RES_SCALE=2` renders at 2560×1440 internally, patch 0022.
- Race brightness, contrast and sky (were dark and flat compared with RPCS3), patch 0023.
- Race HUD size: the timer and position digits were drawn at about 40 %, patch 0024.
- Race frame rate ~3 → 14–21 fps: draw batching on, SPU overlay scan pre-filter (0025), render-pass merging (0026).
- Race frame rate → ~27 fps: FIFO walker woken on put stores, fragment-program scan memo (0027), scene depth read as colour on the GPU (0028).
- Opt-in, ~28 fps together: vertex range remap (0029, `PS3RECOMP_VTX_RANGE_REMAP=1`) and colour copies inside the draw batch (0030, `PS3RECOMP_VK_BATCH_COLOR_COPY=1`).
- Opt-in asynchronous batch flushes (0031, `PS3RECOMP_VK_ASYNC_FLUSH=1`): with 0029 and 0030, ~31 fps racing headless.

Online play is out of scope: the port runs offline.
