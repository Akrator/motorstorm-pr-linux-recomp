// vblank_clock_due (opt-in PS3RECOMP_VBLANK_EXACT=1): the first call ticks once;
// over a simulated minute polled every 4 ms the tick count is 60000/1001 Hz
// to within one tick; a late poll catches up the missed ticks; a stall longer
// than max_burst periods fires max_burst ticks and resyncs instead of
// replaying the rest.
// Build: c++ -std=c++17 -I port port/tests/test_vblank_clock.cpp
#include "vblank_clock.h"
#include <cstdio>

static int checks, failures;
#define T(c, msg) do { checks++; if (!(c)) { failures++; std::fprintf(stderr, "FAIL %s\n", msg); } } while (0)

int main()
{
    vblank_clock c = {};
    const uint64_t t0 = 5000000000ull;
    T(vblank_clock_due(&c, t0, 240) == 1, "first call ticks once");
    T(vblank_clock_due(&c, t0 + 1000000, 240) == 0, "1 ms later nothing is due");
    unsigned long long ticks = 1;
    for (uint64_t t = t0 + 4000000; t <= t0 + 60000000000ull; t += 4000000) ticks += vblank_clock_due(&c, t, 240);
    const double expect = 60.0 * 60000.0 / 1001.0;   /* 3596.4 over 60 s, plus the tick at t0 */
    T(ticks >= (unsigned long long)expect && ticks <= (unsigned long long)expect + 2, "a minute is 3596-3598 ticks (59.94 Hz)");
    std::printf("  ticks in 60 s: %llu (expect %.1f + 1)\n", ticks, expect);

    vblank_clock d = {};
    vblank_clock_due(&d, 0, 240);
    T(vblank_clock_due(&d, 50000000, 240) == 2, "a poll 50 ms late catches up the two ticks due since");
    T(vblank_clock_due(&d, 50000001, 240) == 0, "and nothing more");

    vblank_clock e = {};
    vblank_clock_due(&e, 0, 240);
    T(vblank_clock_due(&e, 10000000000ull, 240) == 240, "a 10 s stall fires the burst limit");
    T(vblank_clock_due(&e, 10000000000ull + 1000, 240) == 0, "and resyncs instead of replaying the rest");
    T(vblank_clock_due(&e, 10000000000ull + 17000000, 240) == 1, "one period after the resync the next tick is due");
    std::printf("vblank clock checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
