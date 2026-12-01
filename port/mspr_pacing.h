/* MotorStorm: Pacific Rift frame pacing (experiment, stage B).
 *
 * The game's vblank handler (code 0x00522448) counts vblanks and lets the next
 * frame proceed when the count reaches a target at guest 0x011478BC. The main
 * loop (0x005226A8) copies that target from its current state each frame: 2 in
 * a race (two vblanks per frame, 30 fps), 1 in menus. PS3RECOMP_MSPR_VBLANK_TARGET=n
 * (opt-in) stores n there before every simulated vblank, overriding the
 * game's choice. Whether the race clock then still runs at real-time speed is
 * exactly what the experiment measures. */
#pragma once
#include <stdint.h>

static const uint32_t kMsprVblankTargetAddr = 0x011478BCu;

/* Store `n` big-endian at the target; 0 leaves the game's value alone. */
static inline void mspr_force_vblank_target(uint8_t* guest, uint32_t n)
{
    if (!guest || !n) return;
    uint8_t* p = guest + kMsprVblankTargetAddr;
    p[0] = (uint8_t)(n >> 24); p[1] = (uint8_t)(n >> 16); p[2] = (uint8_t)(n >> 8); p[3] = (uint8_t)n;
}
