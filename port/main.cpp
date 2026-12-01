/*
 * ps3recomp game project -- entry point template.
 *
 * This is the runner. It boots a lifted title through the toolkit's PPU
 * scaffold: allocate the flat guest VM, load the PPU ELF named on the command
 * line, register the lifted function table and the HLE NID handlers, start a
 * frame clock, and dispatch the entry OPD.
 *
 * The scaffold does the work; nothing below reimplements it. ppu_load_elf,
 * ppu_recomp_register, ppu_hle_init, ppu_sysprx_register, ppu_fs_register,
 * lv2_init_syscalls and ppu_run all come from the toolkit, compiled into this
 * project from PS3RECOMP_DIR (see CMakeLists.txt). What is left here is the
 * part a port owns: which backend to present through, how the frame clock is
 * paced, and whatever diagnostics the title turns out to need.
 *
 * runtime/ppu/tests/boot_main.cpp in the toolkit is the same boot in its
 * fully-instrumented form -- crash filter, hang watchdog, guest-PC sampling
 * profiler. Read it when a boot goes wrong; copy from it what the title
 * needs. It is deliberately not what a fresh project starts with.
 *
 * The one part that IS duplicated from it is the frame clock below, because a
 * port is expected to change its pacing and a shared one would be the wrong
 * shape for that. It was copied faithfully, comments and all. If a pacing bug
 * is fixed in one of the two, look at the other.
 *
 * This builds on Windows, macOS and Linux. CI builds and runs it against the
 * boot smoke title on the last two, and compile-checks it against clang-cl on
 * the first (tools/check_ppu_scaffold.py).
 */

/* The lifter's generated header, which declares ppu_context and the function
 * table. It comes first: everything below is written against that struct. */
#include "ppu_recomp.h"

/* The Win32 names -- Sleep, GetTickCount64, CreateThread, InterlockedIncrement,
 * VirtualAlloc, the scalar typedefs -- from one place. On Windows this is a
 * passthrough to <windows.h>; off Windows the toolkit's shim supplies the same
 * names over pthreads and mmap, so the call sites below are written once. */
#include "win32_compat.h"

#include "port_extension.h"   /* optional build extensions (PORT_EXTENSIONS) */
#include "mspr_pacing.h"     /* stage B frame-pacing experiment (opt-in) */
#include "vblank_clock.h"     /* PS3RECOMP_VBLANK_EXACT (default on) */
#include <chrono>

#include <atomic>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include "guest_arena.h"   /* the 4 GB aligned guest arena, see alloc_guest_vm */
#endif

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>   /* the main thread's run loop, see run_guest */
#include <pthread.h>
#endif

#ifdef _WIN32
/* timeBeginPeriod: <windows.h> arrives with WIN32_LEAN_AND_MEAN set, which
 * excludes the multimedia timer API, so it is asked for by name -- and after
 * windows.h, since timeapi.h uses UINT. No shim exists off Windows because
 * there is nothing to shim: the 15.6 ms default timer granularity this works
 * around is a Windows problem. */
#include <timeapi.h>
#endif

/* ---------------------------------------------------------------------------
 * What the scaffold gives this file
 * -----------------------------------------------------------------------*/
extern "C" {
uint32_t ppu_load_elf(const char* path);      /* ELF -> guest RAM, returns entry OPD */
void     ppu_recomp_register(void);           /* generated: lifted table -> address map */
void     ppu_hle_init(void);                  /* firmware import NID -> HLE handler */
void     ppu_sysprx_register(void);           /* boot-critical CRT (sys_initialize_tls, ...) */
void     ppu_fs_register(void);               /* cellFs over the real game directory */
void     lv2_init_syscalls(void);             /* the lv2 syscall table */
int      ppu_run(uint32_t entry_opd, uint32_t stack_top);

/* This project's own: load whatever real system PRX modules the title needs
 * into guest RAM and register their exports. stubs.cpp has the empty version
 * a game with no lifted PRX wants. */
void     ps3_load_prx_modules(void);

extern const char* ppu_vfs_root;              /* host dir the PS3 mount points map into */
void     ps3_host_quit(const char* why);      /* cellSysutil.c: REQUEST_EXITGAME, then exit 0 */

/* sys_ppu_thread.c: the main thread's stack, as sys_ppu_thread_get_stack_information
 * reports it. Left at 0 it names VM_STACK_BASE, the first created thread's stack. */
extern uint32_t g_ppu_main_stack_addr;
extern uint32_t g_ppu_main_stack_size;

/* The status the guest handed to sys_process_exit. A title that exits that way
 * never returns through ppu_run, so this is only read on the path where the
 * entry function unwound instead. */
extern int     g_sys_process_exit_called;
extern int32_t g_sys_process_exit_code;

/* Host-provided symbols the runtime and the HLE libraries link against. */
uint8_t* vm_base = nullptr;
extern uint32_t ppu_vm_size;                  /* ppu_loader.cpp: the OOB guard */

/* Guest-callback dispatch. g_ps3_guest_caller is the hook the HLE runtime
 * calls back into recompiled code through -- cellSysutil events and the GCM
 * vblank/flip handlers. ppu_guest_call does the OPD -> dispatch. */
typedef void (*ps3_guest_caller_fn)(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t);
extern ps3_guest_caller_fn g_ps3_guest_caller;
uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                        uint64_t, uint64_t, uint64_t, uint64_t);

/* The GCM half of the frame clock. */
void     cellGcmTickVBlank(void);
void     cellGcmTickFlip(void);
int      cellGcm_take_flip_pending(void);
void     cellGcm_rsx_process_fifo(void);      /* drain get -> put */
void     cellGcm_fifo_kick_wait(unsigned ms); /* idle wait, woken by a kick */
unsigned cellGcm_flip_request_count(void);
}

/* ---------------------------------------------------------------------------
 * RSX present backend
 * -----------------------------------------------------------------------*/
/* D3D12 on Windows, Metal on Apple, and the null backend's headless software
 * path anywhere else -- the same selection runtime/host/host_posix.c and the
 * toolkit's boot harness make. All three expose the same three entry points,
 * so the frame clock below is backend-agnostic. */
#if defined(_WIN32)
extern "C" int  rsx_d3d12_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_d3d12_backend_present(void);
extern "C" int  rsx_d3d12_backend_pump_messages(void);
#  define rsx_backend_init    rsx_d3d12_backend_init
#  define rsx_backend_present rsx_d3d12_backend_present
#  define rsx_backend_pump    rsx_d3d12_backend_pump_messages
#  define RSX_BACKEND_NAME    "D3D12"
#elif defined(__APPLE__)
extern "C" int  rsx_metal_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_metal_backend_present(void);
extern "C" int  rsx_metal_backend_pump_messages(void);
#  define rsx_backend_init    rsx_metal_backend_init
#  define rsx_backend_present rsx_metal_backend_present
#  define rsx_backend_pump    rsx_metal_backend_pump_messages
#  define RSX_BACKEND_NAME    "Metal"
#elif defined(PS3RECOMP_RSX_VULKAN)
extern "C" int  rsx_vulkan_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_vulkan_backend_present(void);
extern "C" int  rsx_vulkan_backend_pump_messages(void);
#  define rsx_backend_init    rsx_vulkan_backend_init
#  define rsx_backend_present rsx_vulkan_backend_present
#  define rsx_backend_pump    rsx_vulkan_backend_pump_messages
#  define RSX_BACKEND_NAME    "Vulkan"
#else
extern "C" int  rsx_null_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_null_backend_present(void);
extern "C" int  rsx_null_backend_pump_messages(void);
#  define rsx_backend_init    rsx_null_backend_init
#  define rsx_backend_present rsx_null_backend_present
#  define rsx_backend_pump    rsx_null_backend_pump_messages
#  define RSX_BACKEND_NAME    "null (headless software)"
#endif

/* ---------------------------------------------------------------------------
 * Configuration
 * -----------------------------------------------------------------------*/
/* The flat VM must span every region the PS3 memory map uses, not just the
 * game image: sys_ppu_thread_create puts thread stacks at 0xD0000000, so a
 * smaller arena makes every spawned thread's stack access out of bounds. */
#define VM_SIZE       0x100010000ull   /* the full 32-bit guest space + a 64K guard */
#define STACK_TOP     0x0FF00000u      /* main-thread stack, below the 0x10000000 segment */
#define STACK_SIZE    0x00100000u      /* what the main thread is told it has */
#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720

/* ---------------------------------------------------------------------------
 * Frame clock
 * -----------------------------------------------------------------------*/
/* On real hardware the RSX raises a vblank interrupt about 60 times a second
 * and that is what drives the game's frame loop. With no RSX it is synthesized
 * here: a host thread calls cellGcmTickVBlank/TickFlip, which invoke the
 * handlers the guest registered, and drains the GCM FIFO. Without this the
 * title initialises, registers its handlers and then waits forever.
 *
 * The ticks are driven off real elapsed time rather than off how long present()
 * took. A hidden or occluded window makes present block hard, and pacing the
 * ticks behind it paces the whole game behind it. */
static volatile LONG g_frames_presented = 0;

/* Frames handed to the backend at a guest FLIP boundary -- one per frame the
 * guest actually finished. The presents made before the guest's first flip, so
 * a fresh window is not left blank through a long boot, carry no guest frame
 * and are deliberately not counted. */
extern "C" unsigned ppu_boot_frames_presented(void)
{
    return (unsigned)g_frames_presented;
}

static void present_guest_frame(void)
{
    rsx_backend_present();
    /* This thread increments and guest threads read, so interlocked rather
     * than a volatile ++, which on arm64 is neither atomic nor a fence. */
    InterlockedIncrement(&g_frames_presented);
}

static DWORD WINAPI frame_clock(LPVOID)
{
    const char* title = getenv("PS3_TITLE");
    if (!title || !*title) title = "ps3recomp";

    int rsx_ok = (rsx_backend_init(WINDOW_WIDTH, WINDOW_HEIGHT, title) == 0);
    fprintf(stderr, "[rsx] %s backend init %s\n", RSX_BACKEND_NAME,
            rsx_ok ? "OK -- window open" : "FAILED");

    unsigned  last_flip = 0;
    ULONGLONG next_tick = GetTickCount64();

    for (;;) {
        /* Wait on the FIFO kick event, not a flat Sleep(4): the runtime
         * signals it when the guest needs the walker now (a dry fence queue,
         * a ring recycle, and, opted in, an SPU write of put). Nothing kicks:
         * the same 4 ms. GCM_FIFO_KICK=0 restores the plain sleep. */
        cellGcm_fifo_kick_wait(4);
        ULONGLONG now = GetTickCount64();

        int fired = 0;
        /* PS3RECOMP_VBLANK_EXACT=1: 59.94 Hz on a nanosecond clock (vblank_clock.h)
         * instead of 16 ms steps (62.5 Hz). */
        static int s_exact = -1;
        if (s_exact < 0) { const char* e = getenv("PS3RECOMP_VBLANK_EXACT"); s_exact = e && *e && atoi(e) != 0;
                           if (s_exact) fprintf(stderr, "[frame clock] exact 59.94 Hz vblank\n"); }
        static vblank_clock s_vc;
        const unsigned exact_due = s_exact ? vblank_clock_due(&s_vc, (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
                                       std::chrono::steady_clock::now().time_since_epoch()).count(), 240u) : 0u;
        while (s_exact ? fired < (int)exact_due : ((long long)(now - next_tick) >= 0 && fired < 240)) {
            { static long s_vbt = -1;   /* PS3RECOMP_MSPR_VBLANK_TARGET, see mspr_pacing.h */
              if (s_vbt < 0) { const char* e = getenv("PS3RECOMP_MSPR_VBLANK_TARGET");
                               s_vbt = e ? strtol(e, NULL, 0) : 0; if (s_vbt < 0) s_vbt = 0; }
              if (s_vbt) mspr_force_vblank_target(vm_base, (uint32_t)s_vbt); }
            cellGcmTickVBlank();
            cellGcmTickFlip();
            /* Present a pending flip BEFORE draining any further. The flip
             * fires at a get==put frame boundary on the guest thread, so the
             * batch held right now is exactly the completed frame; presenting
             * after the drain races the guest's next-frame writes and shows a
             * mixed one. */
            if (rsx_ok && cellGcm_take_flip_pending()) {
                present_guest_frame();
                last_flip = cellGcm_flip_request_count();
            }
            /* Drain the FIFO every tick. This is what writes the RSX sync-fence
             * labels the game's per-frame logic blocks on, so it has to keep
             * advancing at 60 Hz even while present() throttles. */
            if (rsx_ok) cellGcm_rsx_process_fifo();
            next_tick += 16;             /* ~60 Hz */
            fired++;
        }
        if (!s_exact && fired >= 240) next_tick = now;   /* fell too far behind -- resync */
        if (auto poll = port_extension()->frame_poll) poll();

        /* Drain at the outer cadence too, not only on the 16 ms tick: titles
         * fence every render pass on a label the drain writes, and one wave of
         * those at 16 ms apiece paces the guest into single-figure frame rates.
         * The real RSX writes them in microseconds. */
        if (rsx_ok) {
            if (cellGcm_take_flip_pending()) {
                present_guest_frame();
                last_flip = cellGcm_flip_request_count();
            }
            cellGcm_rsx_process_fifo();

            if (rsx_backend_pump() != 0) {
                rsx_ok = 0;              /* window closed */
                /* ...so quit, as the console's Quit Game does, instead of
                 * leaving the game running with no window. */
                ps3_host_quit("window closed");
                continue;
            }
            /* Present on a guest flip. A present on a fixed clock can catch the
             * drain mid-frame and flash a partial one. Before the first flip
             * present freely, so the window is not blank during boot. */
            unsigned fc = cellGcm_flip_request_count();
            if (fc != last_flip) {
                present_guest_frame();
                last_flip = fc;
            } else if (fc == 0) {
                rsx_backend_present();
            }
        }
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * VFS root
 * -----------------------------------------------------------------------*/
/* Derive the directory holding PS3_GAME from the EBOOT path
 * <root>/PS3_GAME/USRDIR/EBOOT.elf -> <root>. $PS3_VFS_ROOT overrides. */
static char s_vfs_root[1024];

static void derive_vfs_root(const char* eboot)
{
    const char* env = getenv("PS3_VFS_ROOT");
    if (env && *env) { ppu_vfs_root = env; return; }

    strncpy(s_vfs_root, eboot, sizeof s_vfs_root - 1);
    for (char* p = s_vfs_root; *p; p++) if (*p == '\\') *p = '/';
    /* strip EBOOT.elf, USRDIR and PS3_GAME */
    for (int i = 0; i < 3; i++) { char* s = strrchr(s_vfs_root, '/'); if (s) *s = 0; }
    if (!s_vfs_root[0]) strcpy(s_vfs_root, ".");
    ppu_vfs_root = s_vfs_root;
}

/* ---------------------------------------------------------------------------
 * Guest VM
 * -----------------------------------------------------------------------*/
#ifdef _WIN32
/* Demand-paging for the flat VM: reserve the whole 4 GB guest space, which
 * costs no commit, and commit each 64 KB page on first access. Every 32-bit
 * guest offset is then valid, so a garbage guest pointer reads zero instead of
 * killing the process. Faults outside the arena fall through untouched. */
static LONG WINAPI vm_commit_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        ULONG_PTR fault = ep->ExceptionRecord->ExceptionInformation[1];
        uintptr_t base  = (uintptr_t)vm_base;
        if (vm_base && fault >= base && fault < base + VM_SIZE) {
            void* page = (void*)(fault & ~(uintptr_t)0xFFFF);
            if (VirtualAlloc(page, 0x10000, MEM_COMMIT, PAGE_READWRITE))
                return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

static bool alloc_guest_vm(void)
{
#ifdef _WIN32
    AddVectoredExceptionHandler(1, vm_commit_veh);
    vm_base = (uint8_t*)VirtualAlloc(NULL, VM_SIZE, MEM_RESERVE, PAGE_READWRITE);
    ppu_vm_size = 0;              /* the whole space is backed; no OOB guard needed */
#else
    /* No vectored exception handlers off Windows, so the arena is mapped up
     * front and lazily backed by the OS: only pages the title touches cost
     * anything. It spans the whole 32-bit space plus the guard, as on Windows.
     * It used to stop below 0xE0000000, but the raw SPU windows (local store
     * and problem-state registers, runtime/spu/spu_raw.c) live from there up.
     * Every load and store a title made into one was reported as an
     * out-of-bounds access and dropped, so a raw SPU was never loaded or
     * started, and sys_raw_spu_create, which clears the registers through
     * vm_base directly, wrote past the end of the mapping. With the whole
     * space backed, ppu_vm_size 0 also gives the loader's bounds check the
     * one-compare fast path Windows already has.
     *
     * mmap, not calloc: vm_commit() hands vm_base + addr to mprotect, which
     * takes page-aligned addresses only. glibc serves an allocation this big
     * from its own mmap chunk and returns a pointer 16 bytes past the page
     * start, so every commit failed with EINVAL and sys_memory_allocate
     * answered ENOMEM to every call. And 4 GB aligned, not merely page
     * aligned: the HLE recovers guest addresses by truncating host pointers
     * to 32 bits, as vm_init() guarantees for the toolkit's own arena (see
     * guest_arena.h). */
    vm_base = guest_arena_map(VM_SIZE);
    ppu_vm_size = 0;              /* the whole space is backed; no OOB guard needed */
    if (vm_base && ((uintptr_t)vm_base & 0xFFFFFFFFu)) {
        fprintf(stderr, "guest arena at %p is not 4 GB aligned\n", (void*)vm_base);
        guest_arena_unmap(vm_base, VM_SIZE);
        vm_base = nullptr;
    }
#endif
    return vm_base != nullptr;
}

/* ---------------------------------------------------------------------------
 * Main
 * -----------------------------------------------------------------------*/
static void harness_guest_caller(uint32_t opd, uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3, uint64_t a4,
                                 uint64_t a5, uint64_t a6, uint64_t a7)
{
    ppu_guest_call(opd, a0, a1, a2, a3, a4, a5, a6, a7);
}

/* ---------------------------------------------------------------------------
 * Running the guest
 * -----------------------------------------------------------------------*/
#if defined(__APPLE__)
/* AppKit only runs on the process's main thread. The Metal backend creates
 * its window and pumps its events with dispatch_sync onto the main queue
 * when it is called from any other thread, as it is from the frame clock.
 * With the guest on the main thread nothing ever serviced that queue: the
 * frame clock blocked in its first rsx_backend_init, no vblank or flip was
 * ever delivered and the FIFO never drained. A title that waits for a flip
 * hangs there. So the guest runs on a thread of its own, with the same
 * 256 MB host stack every guest thread gets (sys_ppu_thread.c), and the
 * main thread turns the run loop until ppu_run returns. Headless runs never
 * touch the main queue, which is why CI does not see the difference. */
struct guest_run { uint32_t entry, stack_top; int rc; volatile int done; };

static void* guest_thread(void* arg)
{
    guest_run* g = (guest_run*)arg;
    g->rc = ppu_run(g->entry, g->stack_top);
    __atomic_store_n(&g->done, 1, __ATOMIC_RELEASE);
    CFRunLoopStop(CFRunLoopGetMain());
    return nullptr;
}

static int run_guest(uint32_t entry, uint32_t stack_top)
{
    static guest_run g;
    g.entry = entry; g.stack_top = stack_top; g.rc = 0; g.done = 0;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256u * 1024u * 1024u);
    pthread_t th;
    int err = pthread_create(&th, &attr, guest_thread, &g);
    pthread_attr_destroy(&attr);
    if (err != 0) {
        fprintf(stderr, "[boot] could not start the guest thread (%d)\n", err);
        return -1;
    }
    /* Short slices: CFRunLoopStop only ends a run that is already going. */
    while (!__atomic_load_n(&g.done, __ATOMIC_ACQUIRE))
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.05, false);
    pthread_join(th, nullptr);
    return g.rc;
}
#else
static int run_guest(uint32_t entry, uint32_t stack_top) { return ppu_run(entry, stack_top); }
#endif

/* Registered with atexit when an extension has a stop callback; the flag keeps
 * it to one call even if exit is reached twice. */
static void port_extension_stop_once(void)
{
    static std::atomic<bool> stopped{false};
    if (stopped.exchange(true)) return;
    if (auto stop = port_extension()->stop) stop();
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        printf("usage: %s <PPU ELF>\n", argv[0]);
        return 2;
    }

#ifdef _WIN32
#pragma comment(lib, "winmm.lib")
    /* 1 ms timer resolution. The default granularity is about 15.6 ms, which
     * inflates every shorter wait the title makes and throttles the whole
     * thing. POSIX timers are already fine-grained. */
    timeBeginPeriod(1);
    setvbuf(stdout, NULL, _IONBF, 0);   /* unbuffered: do not lose prints on a kill */
#endif

    printf("=== ps3recomp game runner ===\n");

    /* MotorStorm: Pacific Rift computes its auto-exposure on the CPU from small
     * render targets it reads back from local memory. The draw engine keeps
     * targets on the host GPU and does not trap CPU loads, so without a write-back
     * the title reads stale memory, clamps exposure at its maximum (vertex
     * constant c[33].x = 35.3) and the race renders almost white. Store every
     * drawn target of up to 64x64 pixels into guest memory at each present
     * (ps3recomp eng_writeback_small). An explicit value, including 0 to turn
     * it off, is left alone. */
    if (!getenv("PS3RECOMP_ENG_WRITEBACK_SMALL")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_ENG_WRITEBACK_SMALL", "4096");
#else
        setenv("PS3RECOMP_ENG_WRITEBACK_SMALL", "4096", 0);
#endif
    }
    /* Its velocity passes compute two halves in H0 and store them by reading
     * R0, which on NV40 is the same storage (ps3recomp patch 0016). Without
     * the aliasing model the motion blur reads garbage velocities and the
     * race background turns to grain. Off with PS3RECOMP_FP_HR_ALIAS=0. */
    if (!getenv("PS3RECOMP_FP_HR_ALIAS")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_FP_HR_ALIAS", "1");
#else
        setenv("PS3RECOMP_FP_HR_ALIAS", "1", 0);
#endif
    }
    /* It renders the race into 1265x711 of its 1280x720 targets, and its post
     * passes read them through matching smaller textures (1266x712). Bound as
     * the whole surface, those reads stretched over 1280 and pulled the
     * never-rendered right-hand columns in as a dark strip. Sample a cropped
     * copy instead (ps3recomp patch 0017). Off with
     * PS3RECOMP_ENG_SAMPLE_SUBRECT=0. */
    if (!getenv("PS3RECOMP_ENG_SAMPLE_SUBRECT")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_ENG_SAMPLE_SUBRECT", "1");
#else
        setenv("PS3RECOMP_ENG_SAMPLE_SUBRECT", "1", 0);
#endif
    }
    /* Its soft particles (exhaust, dust, smoke) take their shape from small 3D
     * density textures. Without real volume textures they were sampled as a
     * flat first slice and drew as black boxes (ps3recomp patch 0018). Off
     * with PS3RECOMP_VK_TEXTURE_3D=0. */
    if (!getenv("PS3RECOMP_VK_TEXTURE_3D")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_VK_TEXTURE_3D", "1");
#else
        setenv("PS3RECOMP_VK_TEXTURE_3D", "1", 0);
#endif
    }
    /* Texture sharpness (ps3recomp patch 0019): honour the title's LOD bias
     * (-0.8 on most scene textures), and filter mipmapped textures with 16x
     * anisotropy -- an enhancement over the console, which mostly asks for none,
     * so the ground at grazing angles does not smear. Off with
     * PS3RECOMP_ENG_LOD_BIAS=0 / PS3RECOMP_VK_ANISO=0 (or =1 for the title's own
     * per-texture request). */
    if (!getenv("PS3RECOMP_ENG_LOD_BIAS")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_ENG_LOD_BIAS", "1");
#else
        setenv("PS3RECOMP_ENG_LOD_BIAS", "1", 0);
#endif
    }
    if (!getenv("PS3RECOMP_VK_ANISO")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_VK_ANISO", "16");
#else
        setenv("PS3RECOMP_VK_ANISO", "16", 0);
#endif
    }
    /* Its race loader hands work between threads through sys_lwcond. The
     * signals were no-ops and every wait slept 1 ms, so a race took about
     * 100 s to load with the CPU mostly idle; with real wake-ups it loads in
     * about 10 s (ps3recomp patch 0020). Off with PS3RECOMP_LWCOND_WAKE=0. */
    if (!getenv("PS3RECOMP_LWCOND_WAKE")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_LWCOND_WAKE", "1");
#else
        setenv("PS3RECOMP_LWCOND_WAKE", "1", 0);
#endif
    }
    /* The scene's MRT target 1 is a 1/16 luminance copy that the title
     * decodes with x^2 for auto-exposure; the packer's sRGB encode applied
     * to it inflated the measured luminance and left the race dark and flat
     * (exposure 0.65 instead of ~2.5). Encode only target 0 (ps3recomp patch
     * 0023). Back to all targets with PS3RECOMP_FP_SRGB_MRT_MASK=F. */
    if (!getenv("PS3RECOMP_FP_SRGB_MRT_MASK")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_FP_SRGB_MRT_MASK", "1");
#else
        setenv("PS3RECOMP_FP_SRGB_MRT_MASK", "1", 0);
#endif
    }
    /* cellFont pixel sizes are em sizes (libfont is FreeType-based). The race
     * HUD font kab_plain.ttf has vertical metrics spanning 2.7 em, so sizing by
     * ascent - descent drew the timer and position digits at 0.37x (ps3recomp
     * patch 0024). Back to the old rule with PS3RECOMP_FONT_EM_SCALE=0. */
    if (!getenv("PS3RECOMP_FONT_EM_SCALE")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_FONT_EM_SCALE", "1");
#else
        setenv("PS3RECOMP_FONT_EM_SCALE", "1", 0);
#endif
    }
    /* Racing was paced by one GPU submit-and-wait per draw (over 1000 per
     * frame): the title polls the GCM REF word until the RSX catches up.
     * The Vulkan backend's draw batching (up to 512 draws per submission)
     * takes racing from ~3 to 7-12 fps. Off with VK_DRAW_BATCH=0. */
    if (!getenv("VK_DRAW_BATCH")) {
#ifdef _WIN32
        _putenv_s("VK_DRAW_BATCH", "1");
#else
        setenv("VK_DRAW_BATCH", "1", 0);
#endif
    }
    /* The SPU overlay scan compared every 16-byte offset of every DMA GET with
     * every embedded module head: 14 % of a race's CPU time. A hashed head
     * pre-filter gives the same result. Off with PS3RECOMP_SPU_OVL_FILTER=0. */
    if (!getenv("PS3RECOMP_SPU_OVL_FILTER")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_SPU_OVL_FILTER", "1");
#else
        setenv("PS3RECOMP_SPU_OVL_FILTER", "1", 0);
#endif
    }
    /* Even batched, every draw opened its own render pass behind a full
     * barrier, so the GPU ran a frame's ~1400 draws one after another.
     * Consecutive draws into the same target now share a pass: racing went
     * from 7-12 to 14-21 fps. Off with PS3RECOMP_VK_RP_MERGE=0. */
    if (!getenv("PS3RECOMP_VK_RP_MERGE")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_VK_RP_MERGE", "1");
#else
        setenv("PS3RECOMP_VK_RP_MERGE", "1", 0);
#endif
    }
    /* The FIFO walker drained only when kicked or every 4 ms, and the game
     * advances put with plain stores, so each fence wait could cost 4 ms.
     * Wake it on PPU stores and SPU transfers of the put word: racing ~18-20
     * -> ~21.6 fps. Off with PS3RECOMP_GCM_PPU_PUT_KICK=0 / _SPU_PUT_KICK=0. */
    if (!getenv("PS3RECOMP_GCM_PPU_PUT_KICK")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_GCM_PPU_PUT_KICK", "1");
#else
        setenv("PS3RECOMP_GCM_PPU_PUT_KICK", "1", 0);
#endif
    }
    if (!getenv("PS3RECOMP_GCM_SPU_PUT_KICK")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_GCM_SPU_PUT_KICK", "1");
#else
        setenv("PS3RECOMP_GCM_SPU_PUT_KICK", "1", 0);
#endif
    }
    /* The fragment-program scans (size, structural hash, sampled, gamma and
     * expand units) ran on every draw: ~11 % of the RSX thread for a few
     * programs. Remember them per program while its bytes are unchanged.
     * Off with PS3RECOMP_ENG_FP_MEMO=0. */
    if (!getenv("PS3RECOMP_ENG_FP_MEMO")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_ENG_FP_MEMO", "1");
#else
        setenv("PS3RECOMP_ENG_FP_MEMO", "1", 0);
#endif
    }
    /* The scene depth is sampled as A8R8G8B8 about twice a frame (soft
     * particles, post effects). Without the backend's depth_as_color it was
     * stored into guest memory each time: a GPU wait, a readback and a CPU
     * conversion of 2560x720. Racing 22.4 -> 26.9 fps. Off with
     * PS3RECOMP_VK_DEPTH_AS_COLOR=0. */
    if (!getenv("PS3RECOMP_VK_DEPTH_AS_COLOR")) {
#ifdef _WIN32
        _putenv_s("PS3RECOMP_VK_DEPTH_AS_COLOR", "1");
#else
        setenv("PS3RECOMP_VK_DEPTH_AS_COLOR", "1", 0);
#endif
    }
    /* Frame pacing as on the console (NOTES.md, stage C iteration 4). The game
     * holds each frame with an RSX SEMAPHORE_ACQUIRE that its vblank handler
     * releases after two vblanks, and races step a fixed 1/30 s a frame.
     * Without these the race clock followed the frame rate (7 % fast at 34 fps,
     * 9 % slow at 29). Each can be turned off with =0. */
    {
        static const char* const pacing[][2] = {
            { "GCM_SEMA_ACQUIRE", "1" },            /* the GPU waits at the game's semaphore */
            { "GCM_SEMA_ACQUIRE_MS", "100" },       /* ... at most 100 ms per acquire */
            { "PS3RECOMP_GCM_VBLANK_EACH", "1" },   /* one handler call per vblank tick */
            { "PS3RECOMP_VBLANK_EXACT", "1" },      /* 59.94 Hz, not 62.5 */
        };
        for (const auto& kv : pacing)
            if (!getenv(kv[0])) {
#ifdef _WIN32
                _putenv_s(kv[0], kv[1]);
#else
                setenv(kv[0], kv[1], 0);
#endif
            }
    }

    /* Build extensions (port_extension.h): null unless one is registered. */
    if (auto prepare = port_extension()->prepare) prepare(argv[1]);

    if (!alloc_guest_vm()) {
        fprintf(stderr, "ERROR: could not allocate the guest address space\n");
        return 1;
    }

    uint32_t entry = ppu_load_elf(argv[1]);
    if (!entry) {
        fprintf(stderr, "ERROR: could not load %s\n", argv[1]);
        return 1;
    }

    derive_vfs_root(argv[1]);
    printf("[boot] VFS root: %s\n", ppu_vfs_root);

    ppu_recomp_register();   /* lifted function table -> address map */
    ps3_load_prx_modules();  /* this game's lifted system PRX, if it has any */
    ppu_hle_init();          /* firmware import NID -> HLE handlers */
    ppu_sysprx_register();   /* boot-critical CRT */
    ppu_fs_register();       /* cellFs over the game directory */
    lv2_init_syscalls();     /* the lv2 syscall table */

    /* Install the guest-callback hook, then start the frame clock. It no-ops
     * until the title registers its vblank and flip handlers during init. */
    g_ps3_guest_caller = harness_guest_caller;
    if (auto start = port_extension()->start) start(argv[1]);
    /* stop runs once at process exit, whichever path ends the run. */
    if (port_extension()->stop) std::atexit(port_extension_stop_once);
    CreateThread(NULL, 4u * 1024 * 1024, frame_clock, NULL, 0, NULL);

    printf("\n[boot] dispatching entry OPD 0x%08X (stack top 0x%08X)\n\n",
           entry, STACK_TOP);

    /* A title that reads its own stack bounds (to find data its parent left
     * below the top, say) gets the stack it really runs on. */
    g_ppu_main_stack_addr = STACK_TOP - STACK_SIZE;
    g_ppu_main_stack_size = STACK_SIZE;

    int rc = run_guest(entry, STACK_TOP);
    printf("\n[boot] ppu_run returned %d (entry function unwound)\n", rc);

    /* A title that called sys_process_exit never reaches this line: that path
     * ends in the host exit(). Getting here means the entry function returned
     * instead, so hand back the status the guest published if it published
     * one. Returning a hardcoded 0 would report success for a run that never
     * got anywhere. */
    return g_sys_process_exit_called ? (int)g_sys_process_exit_code : 0;
}
