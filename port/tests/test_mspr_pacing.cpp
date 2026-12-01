// mspr_force_vblank_target: n is stored big-endian at the game's vblank
// target; 0 leaves the guest's value alone; nothing next to it changes.
// Build: c++ -std=c++17 -I port port/tests/test_mspr_pacing.cpp
#include "mspr_pacing.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

static int checks, failures;
#define T(c, msg) do { checks++; if (!(c)) { failures++; std::fprintf(stderr, "FAIL %s\n", msg); } } while (0)

int main()
{
    const size_t size = kMsprVblankTargetAddr + 16;
    uint8_t* g = (uint8_t*)std::calloc(1, size);
    if (!g) return 1;
    uint8_t* t = g + kMsprVblankTargetAddr;
    t[3] = 2;                                   /* the game's race value, big-endian 2 */
    t[-1] = 0xAA; t[4] = 0xBB;                  /* neighbours */
    mspr_force_vblank_target(g, 0);
    T(t[0] == 0 && t[1] == 0 && t[2] == 0 && t[3] == 2, "0 leaves the game's value alone");
    mspr_force_vblank_target(g, 1);
    T(t[0] == 0 && t[1] == 0 && t[2] == 0 && t[3] == 1, "1 is stored big-endian");
    mspr_force_vblank_target(g, 0x01020304u);
    T(t[0] == 1 && t[1] == 2 && t[2] == 3 && t[3] == 4, "byte order is big-endian");
    T(t[-1] == 0xAA && t[4] == 0xBB, "the neighbouring bytes are untouched");
    mspr_force_vblank_target(nullptr, 1);       /* no guest memory: nothing happens */
    T(1, "a null guest pointer is ignored");
    std::printf("mspr pacing checks=%d failures=%d\n", checks, failures);
    std::free(g);
    return failures ? 1 : 0;
}
