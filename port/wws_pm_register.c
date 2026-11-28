/* Registers the lifted Wws_Job SPURS policy module (PM).
 *
 * Source: EBOOT.ELF guest EA 0x00FFCC80 (file offset 0xFECC80), 0x2D00 bytes,
 * sha256 145395f1434fbdbb7a9596795bf0cc439b691e25d624cee9d87c1de6aeddfd0d.
 * The game adds three "Wws_Job" workloads with this PM; the runtime loads it at
 * LS 0xA00 and dispatches by spu_workload_fingerprint() of the guest bytes:
 * 0x093FC7EE6C9F7E84 (as logged by cellSpurs "PM NOT LIFTED", and confirmed by
 * the SPU_DUMP_MISS dump being byte-identical to the file cut).
 * Lifted by: wrap_spu_elf.py --base 0xA00 --entry 0xA00, then
 *            spu_lifter.py --auto-functions --symbol-prefix wwspm_ (187 functions). */
#include "spu_workload.h"

extern void spu_begin_image(int image_id);
extern void wwspm_spu_recomp_register(void);
extern void wwspm_spu_func_00000A00(spu_context* ctx);

#define WWS_PM_FINGERPRINT 0x093FC7EE6C9F7E84ULL
#define WWS_PM_IMAGE_ID    0x57575350 /* 'WWSP': outside the 26 ELF ids and job-module ids 200..230 */

__attribute__((constructor)) static void wws_pm_register(void)
{
    spu_begin_image(WWS_PM_IMAGE_ID);
    wwspm_spu_recomp_register();
    spu_workload_register_img(WWS_PM_FINGERPRINT, wwspm_spu_func_00000A00,
                              WWS_PM_IMAGE_ID, "Wws_Job policy module");
    spu_begin_image(0);
}
