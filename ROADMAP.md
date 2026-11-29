# Roadmap

What is planned for the MotorStorm: Pacific Rift port, roughly in order. The current state of each area is in the
status table in the [README](README.md); the evidence and working log are in [NOTES.md](NOTES.md). Rendering fixes go
into `patches/` as changes against ps3recomp, with a regression test each.

## Loading time
0. **Shorter loading** (next). Loading a race takes about three minutes. Profile the loading screen (SPU task work,
   shader compilation, file reads, waiting) and remove the main cost, for example with a shader cache on disk.
   This also speeds up every test run.

## Rendering
1. **Higher resolutions**. An internal resolution scale (for example 2560×1440 from the native 1280×720):
   render targets, viewports, scissors and post-processing scaled together, while anything the game reads back with
   the CPU stays at native size. The ground in particular still looks low-resolution at the native 1265×711.
2. **Other tracks, vehicles, weather and time of day.** So far only Kanaloa Bay in daylight has been checked.
   Night and rain stress lighting, fog and post-processing differently.
3. **Split screen.** Two viewports, with scissors and post-processing per view.
4. **Texture detail.** Check the remaining texture paths (mip uploads, detail and normal maps) once higher
   resolutions are in.

## Performance and stability
5. **Performance.** Measure frame rate and the cost per pass with diagnostics off; check frame pacing over long
   runs.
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

Online play is out of scope: the port runs offline.
