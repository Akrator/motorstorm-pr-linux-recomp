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

/* The runtime's ppu_context (gpr[2] is the TOC). Not a lifted ppu_recomp.h:
 * the game's and libsre's each sit in their own directory. */
#include "ppu_context.h"
typedef void (*ppu_fn_t)(ppu_context*);
typedef struct { uint64_t addr; ppu_fn_t func; const char* name; } libsre_func_entry;

#include "spu_workload.h"     /* spu_taskset_snapshot */
extern "C" {
#include "spurs_taskset.h"    /* CSTS_* offsets, spurs_bitset_test */
}

extern "C" {
void spu_taskset_signal_task(uint32_t taskset_ea, uint32_t taskId);
extern uint8_t* vm_base;
extern const libsre_func_entry libsre_function_table[];
extern const uint64_t libsre_function_table_count;
void ppu_register_function(uint64_t addr, ppu_fn_t fn);
void ps3_hle_register_ctx(uint32_t nid, const char* name, ppu_fn_t fn);
}
/* The lifter emits function bodies with C++ linkage (only its table is extern "C"). */
void libsre_func_02017134(ppu_context* ctx);  /* _cellSpursLFQueueInitialize */
void libsre_func_020171B8(ppu_context* ctx);  /* _cellSpursLFQueuePushBody */
void libsre_func_020127CC(ppu_context* ctx);  /* LFQueue waiter-wake callback (SPU-side waiters) */

/* The LFQueue completion wakes SPU-side waiters through a callback that the
 * firmware reaches with an indirect call (descriptor at 0x0203163C). It is
 * re-registered at its address so the call lands here first.
 *
 * The callback gets (owner, waiter). owner's low nibble 1 means a SPURS
 * instance; waiter = (workload id << 8) | task id. The firmware then looks the
 * taskset up by workload id in the SPURS instance and signals the task. That
 * lookup fails with INVAL here because ps3recomp's HLE creates every taskset
 * with workload id 0 and never enters it in the SPURS workload table (see
 * NOTES.md). So: run the firmware first; if it refuses a SPURS-owned waiter,
 * resolve the taskset through the runtime (same SPURS instance, task marked
 * waiting) and deliver the signal with the runtime's own task-signal path. */
static const uint32_t kSpursTaskErrorInval = 0x80410902u;

static uint32_t be32_at(uint32_t ea)
{
    const uint8_t* p = vm_base + ea;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* The queue the current thread is pushing (set by the PushBody wrapper), so a
 * wake can be matched to the task that consumes that queue. */
static thread_local uint32_t t_push_queue = 0;

static bool task_args_hold(uint32_t ts, uint32_t task_id, uint32_t ea)
{
    const uint32_t args = spurs_taskset_taskinfo_ea(ts, task_id) + TI_ARGS;
    for (uint32_t o = 0; o < 16; o += 4)
        if (be32_at(args + o) == ea) return true;
    return false;
}

/* Which taskset of `spurs_ea` owns the waiting task `task_id`? In order:
 *  1. the one whose task got the pushed queue in its arguments (a consumer task
 *     is handed its queue at creation, e.g. edgezlib: arg[0] = queue);
 *  2. one whose WAITING bit is set for the task -- the runtime's native
 *     WAIT_SIGNAL parks the task host-side without publishing that guest bit
 *     (observed waiting=0, enabled=ready=task bit), so usually none;
 *  3. one in which the task is enabled.
 * Several candidates at the deciding level are reported; the first is used. */
static uint32_t find_waiting_taskset(uint32_t spurs_ea, uint32_t task_id)
{
    uint32_t sets[32];
    int n = spu_taskset_snapshot(sets, 32);
    if (n > 32) n = 32;
    uint32_t by_queue = 0, waiting = 0, enabled = 0;
    int n_queue = 0, n_waiting = 0, n_enabled = 0;
    for (int i = 0; i < n; i++) {
        const uint32_t ts = sets[i];
        const uint32_t owner_spurs = be32_at(ts + CSTS_SPURS + 4);   /* low word of the be u64 */
        if (owner_spurs != spurs_ea) continue;
        if (!spurs_bitset_test(ts + CSTS_ENABLED, task_id)) continue;
        if (t_push_queue && task_args_hold(ts, task_id, t_push_queue)) { if (!by_queue) by_queue = ts; n_queue++; }
        if (spurs_bitset_test(ts + CSTS_WAITING, task_id)) { if (!waiting) waiting = ts; n_waiting++; }
        if (!enabled) enabled = ts;
        n_enabled++;
    }
    const uint32_t found = by_queue ? by_queue : waiting ? waiting : enabled;
    const int matches = by_queue ? n_queue : waiting ? n_waiting : n_enabled;
    if (matches > 1)
        fprintf(stderr, "[libsre-lle] wake: %d tasksets of spurs %08X match task %u (%s, queue %08X); using %08X\n",
                matches, spurs_ea, task_id, by_queue ? "queue arg" : waiting ? "waiting" : "enabled",
                t_push_queue, found);
    return found;
}

static void lfqueue_wake_callback(ppu_context* ctx)
{
    const uint32_t owner = (uint32_t)ctx->gpr[3];
    const uint32_t waiter = (uint32_t)ctx->gpr[4];
    libsre_func_020127CC(ctx);
    const uint32_t rc = (uint32_t)ctx->gpr[3];
    if (rc != kSpursTaskErrorInval || (owner & 0xF) != 1) {
        if (rc != 0)
            fprintf(stderr, "[libsre-lle] wake(owner=%08X waiter=%08X) -> %08X (firmware)\n", owner, waiter, rc);
        return;
    }
    const uint32_t spurs_ea = owner & ~0xFu;
    const uint32_t task_id = waiter & 0xFFu;
    const uint32_t ts = find_waiting_taskset(spurs_ea, task_id);
    if (!ts) {
        fprintf(stderr, "[libsre-lle] wake(owner=%08X waiter=%08X): no taskset of spurs %08X has task %u waiting -> %08X\n",
                owner, waiter, spurs_ea, task_id, rc);
        uint32_t sets[32];
        int n = spu_taskset_snapshot(sets, 32);
        for (int i = 0; i < n && i < 32; i++) {
            const uint32_t t = sets[i];
            fprintf(stderr, "[libsre-lle]   taskset %08X: spurs=%08X%08X wid=%u running=%08X ready=%08X enabled=%08X signalled=%08X waiting=%08X\n",
                    t, be32_at(t + CSTS_SPURS), be32_at(t + CSTS_SPURS + 4), be32_at(t + CSTS_WID),
                    be32_at(t + 0x00), be32_at(t + 0x10), be32_at(t + CSTS_ENABLED),
                    be32_at(t + CSTS_SIGNALLED), be32_at(t + CSTS_WAITING));
        }
        return;
    }
    spu_taskset_signal_task(ts, task_id);
    ctx->gpr[3] = 0;   /* CELL_OK */
    static int logged = 0;
    if (logged++ < 8 || getenv("LIBSRE_LLE_TRACE"))
        fprintf(stderr, "[libsre-lle] wake(owner=%08X waiter=%08X): signalled taskset %08X task %u via runtime\n",
                owner, waiter, ts, task_id);
}


static const uint32_t kLibsreBase = 0x02000000u;
static const uint64_t kLibsreToc  = 0x02039AB0ull;
static const uint32_t kLibsreSpan = 0x00100000u;   /* reserved window for image + data */

/* Call a libsre export with r2 switched to the module's TOC, as the PRX's own
 * import trampoline would, and restore the caller's TOC afterwards. */
/* LIBSRE_LLE_DUMPQ=1: print the queue's 128-byte line (big-endian words) around
 * each bridged call, to see who changes which field. */
static void dump_queue_line(const char* tag, uint32_t q)
{
    if (!getenv("LIBSRE_LLE_DUMPQ") || !q) return;
    fprintf(stderr, "[libsre-lle]   %s q=%08X:", tag, q);
    for (uint32_t o = 0; o < 128; o += 4) {
        const uint8_t* p = vm_base + q + o;
        if (o % 32 == 0) fprintf(stderr, "\n[libsre-lle]     +%02X:", o);
        fprintf(stderr, " %02X%02X%02X%02X", p[0], p[1], p[2], p[3]);
    }
    fprintf(stderr, "\n");
}

template <ppu_fn_t Fn>
static void call_with_libsre_toc(ppu_context* ctx)
{
    static int logged = 0;
    const bool log = logged < 16 || getenv("LIBSRE_LLE_TRACE");
    const bool is_push = (Fn == libsre_func_020171B8);
    uint64_t a3 = ctx->gpr[3], a4 = ctx->gpr[4], a5 = ctx->gpr[5], a6 = ctx->gpr[6];
    uint64_t a7 = ctx->gpr[7], a8 = ctx->gpr[8];
    const uint32_t q = (uint32_t)(is_push ? a3 : a4);   /* Initialize(owner, q, ...), PushBody(q, ...) */
    if (log) dump_queue_line("before", q);
    uint64_t saved_r2 = ctx->gpr[2];
    ctx->gpr[2] = kLibsreToc;
    if (is_push) t_push_queue = q;
    Fn(ctx);
    if (is_push) t_push_queue = 0;
    ctx->gpr[2] = saved_r2;
    if (log) {
        logged++;
        fprintf(stderr, "[libsre-lle] %s(r3=%08llX r4=%08llX r5=%08llX r6=%08llX r7=%08llX r8=%08llX) -> r3=%08X\n",
                is_push ? "PushBody" : "Initialize",
                (unsigned long long)a3, (unsigned long long)a4, (unsigned long long)a5,
                (unsigned long long)a6, (unsigned long long)a7, (unsigned long long)a8,
                (uint32_t)ctx->gpr[3]);
        dump_queue_line("after ", q);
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
    ppu_register_function(0x020127CCull, lfqueue_wake_callback);

    ps3_hle_register_ctx(0x011EE38Bu, "_cellSpursLFQueueInitialize [libsre LLE]",
                         call_with_libsre_toc<libsre_func_02017134>);
    ps3_hle_register_ctx(0x8A85674Du, "_cellSpursLFQueuePushBody [libsre LLE]",
                         call_with_libsre_toc<libsre_func_020171B8>);
    fprintf(stderr, "[libsre-lle] %llu functions registered; LFQueue Initialize/PushBody bound\n",
            (unsigned long long)libsre_function_table_count);
}
