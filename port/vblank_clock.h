/* Exact vblank clock (opt-in PS3RECOMP_VBLANK_EXACT=1).
 *
 * frame_clock ticked every 16 ms of GetTickCount64: 62.5 Hz. A title that
 * steps game time per vblank (MotorStorm: Pacific Rift races take two per
 * frame at 1/30 s) then runs 4 % fast. This clock ticks at the PS3's NTSC
 * rate, 60000/1001 Hz (16.683 ms), on a nanosecond timebase, catching up at
 * most `max_burst` ticks at once and resyncing after a longer stall, as the
 * old loop did with its 240-tick bound. */
#pragma once
#include <stdint.h>

static const uint64_t kVblankPeriodNs = 16683333ull;   /* 1e9 * 1001 / 60000 */

typedef struct vblank_clock { uint64_t next_ns; int started; } vblank_clock;

/* Ticks due at `now_ns` (each one advances the schedule by a period). After
 * more than max_burst periods behind, the schedule restarts at now. */
static inline unsigned vblank_clock_due(vblank_clock* c, uint64_t now_ns, unsigned max_burst)
{
    if (!c->started) { c->started = 1; c->next_ns = now_ns; }
    unsigned n = 0;
    while (now_ns >= c->next_ns && n < max_burst) { c->next_ns += kVblankPeriodNs; n++; }
    if (n == max_burst && now_ns >= c->next_ns) c->next_ns = now_ns + kVblankPeriodNs;   /* fell too far behind */
    return n;
}
