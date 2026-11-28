/* libsre LLE bridge: run the real firmware SPURS LFQueue producer.
 *
 * Why: the edgezlib inflate task (SPURS task 0) consumes an LFQueue that the
 * PPU fills with _cellSpursLFQueuePushBody. ps3recomp has no HLE for that NID,
 * so the push was faked as CELL_OK and the task waited in WAIT_SIGNAL forever.
 * The consumer is lifted SPU code that drives the queue line in guest memory
 * with GETLLAR/PUTLLC, so the producer must speak exactly the firmware's
 * protocol. Rather than re-derive it, run the firmware's own code.
 *
 * Inputs (all user-supplied, kept out of any repository, see work/NOTES.md):
 *   - libsre.prx decrypted from the user's own FW 4.93 install,
 *   - relocated by tools/lift_prx.py --base 0x02000000 (TOC 0x02039AB0),
 *   - lifted by tools/ppu_lifter.py --raw --hle-stubs --symbol-prefix libsre_.
 * The image file is read at startup ($LIBSRE_IMAGE, else the default path);
 * if it is missing, nothing is bound and the HLE behaviour is unchanged.
 *
 * Bound to the lifted code (first registration of a NID wins, and this hook
 * runs before ppu_hle_init):
 *   _cellSpursLFQueueInitialize  0x011EE38B -> code 0x02017134
 *   _cellSpursLFQueuePushBody    0x8A85674D -> code 0x020171B8
 * Attach/DetachLv2EventQueue stay HLE: the firmware versions connect events to
 * the real SPURS SPU thread group and read SPU LS, which this runtime's
 * host-thread SPURS does not provide. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>

struct ppu_context;
typedef void (*ppu_fn_t)(ppu_context*);
typedef struct { uint64_t addr; ppu_fn_t func; const char* name; } libsre_func_entry;

extern "C" {
extern uint8_t* vm_base;
extern const libsre_func_entry libsre_function_table[];
extern const uint64_t libsre_function_table_count;
void ppu_register_function(uint64_t addr, ppu_fn_t fn);
void ps3_hle_register_ctx(uint32_t nid, const char* name, ppu_fn_t fn);
}
/* The lifter emits function bodies with C++ linkage (only its table is extern "C"). */
void libsre_func_02017134(ppu_context* ctx);  /* _cellSpursLFQueueInitialize */
void libsre_func_020171B8(ppu_context* ctx);  /* _cellSpursLFQueuePushBody */

/* The runtime's ppu_context (gpr[2] is the TOC). Not a lifted ppu_recomp.h:
 * the game's and libsre's each sit in their own directory. */
#include "ppu_context.h"

static const uint32_t kLibsreBase = 0x02000000u;
static const uint64_t kLibsreToc  = 0x02039AB0ull;
static const uint32_t kLibsreSpan = 0x00100000u;   /* reserved window for image + data */

/* Call a libsre export with r2 switched to the module's TOC, as the PRX's own
 * import trampoline would, and restore the caller's TOC afterwards. */
template <ppu_fn_t Fn>
static void call_with_libsre_toc(ppu_context* ctx)
{
    static int logged = 0;
    const bool log = logged < 16 || getenv("LIBSRE_LLE_TRACE");
    uint64_t a3 = ctx->gpr[3], a4 = ctx->gpr[4], a5 = ctx->gpr[5], a6 = ctx->gpr[6];
    uint64_t saved_r2 = ctx->gpr[2];
    ctx->gpr[2] = kLibsreToc;
    Fn(ctx);
    ctx->gpr[2] = saved_r2;
    if (log) {
        logged++;
        fprintf(stderr, "[libsre-lle] %s(r3=%08llX r4=%08llX r5=%08llX r6=%08llX) -> r3=%08X\n",
                Fn == libsre_func_020171B8 ? "PushBody" : "Initialize",
                (unsigned long long)a3, (unsigned long long)a4, (unsigned long long)a5,
                (unsigned long long)a6, (uint32_t)ctx->gpr[3]);
    }
}

static bool load_libsre_image(void)
{
    const char* path = getenv("LIBSRE_IMAGE");
    if (!path || !*path) path = LIBSRE_IMAGE_DEFAULT;
    FILE* f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "[libsre-lle] no image at %s -- LFQueue stays HLE\n", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || (unsigned long)n > kLibsreSpan) {
        fprintf(stderr, "[libsre-lle] bad image size %ld -- LFQueue stays HLE\n", n);
        fclose(f);
        return false;
    }
    memset(vm_base + kLibsreBase, 0, kLibsreSpan);   /* image, then zeroed data/bss tail */
    size_t got = fread(vm_base + kLibsreBase, 1, (size_t)n, f);
    fclose(f);
    if (got != (size_t)n) {
        fprintf(stderr, "[libsre-lle] short read %zu/%ld -- LFQueue stays HLE\n", got, n);
        return false;
    }
    fprintf(stderr, "[libsre-lle] image %s (%ld bytes) at 0x%08X\n", path, n, kLibsreBase);
    return true;
}

extern "C" void ps3_load_prx_modules(void)
{
    if (getenv("LIBSRE_LLE") && atoi(getenv("LIBSRE_LLE")) == 0) {
        fprintf(stderr, "[libsre-lle] disabled by LIBSRE_LLE=0\n");
        return;
    }
    if (!load_libsre_image()) return;

    for (uint64_t i = 0; i < libsre_function_table_count; i++)
        ppu_register_function(libsre_function_table[i].addr, libsre_function_table[i].func);

    ps3_hle_register_ctx(0x011EE38Bu, "_cellSpursLFQueueInitialize [libsre LLE]",
                         call_with_libsre_toc<libsre_func_02017134>);
    ps3_hle_register_ctx(0x8A85674Du, "_cellSpursLFQueuePushBody [libsre LLE]",
                         call_with_libsre_toc<libsre_func_020171B8>);
    fprintf(stderr, "[libsre-lle] %llu functions registered; LFQueue Initialize/PushBody bound\n",
            (unsigned long long)libsre_function_table_count);
}
