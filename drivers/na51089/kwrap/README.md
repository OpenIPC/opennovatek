# open_kwrap (vendor `hdal/kwrap.ko`, NA51089)

The VOS kernel wrapper: semaphores, flags, tasks, spinlocks, files, perf
marks, cache maintenance and contiguous memory for the HDAL modules, and
`/dev/nvt_vos` for the user-space VOS library. Everything but the memory
calls is NA51103's open_kwrap ([../../na51103/kwrap/](../../na51103/kwrap/)),
compiled here through wrappers; read its README for the interface.

The vendor module is kwrap 1.00.003, whose source is in OpenIPC/linux
(`drivers/soc/nvt/nvt_hdal/vos`). Its `vos_flag_wait*` and `vos_sem_wait*`
sleep in `TASK_UNINTERRUPTIBLE`, so every HDAL task that waits for its next
frame counts as load: an idle NT98566 camera shows a load average near 30.
The waits here sleep in `TASK_IDLE`.

## Same as NA51103

- `/dev/nvt_vos`: the `VOS_*_IOCMD_*` numbers and argument layouts of the
  AArch32 build (NA51089 SDK `vos/drivers/source/include/vos_ioctl.h`).
- `/proc/nvt_vos/*`, the module parameters (`max_flag_count`,
  `max_task_count`, `max_sem_count`, `rtos_*_debug_level`,
  `vos_ioctl_debug_level`).
- All 77 exports of the vendor module.

## Different on NA51089

| | NA51089 | NA51103 |
|---|---|---|
| `struct vk_semaphore` | 64 bytes | 128 bytes |
| `vk_spinlock_t` | 64 bytes | 96 bytes |
| contiguous memory | `vos_mem_init_cma_info`, `vos_mem_alloc_from_cma`, `vos_mem_release_from_cma` (CMA area 0) | `vos_mem_init_info`, `vos_mem_alloc_cma`/`_contiguous`, `vos_mem_release_cma`/`_contiguous` |
| kernel fmem | `<mach/fmem.h>`: CMA only, `fmem_dcache_sync_by_cpu()` | `<linux/soc/nvt/fmem.h>`: CMA or kernel pages, `fmem_dcache_sync_on()` |
| tasklets | not exported by the vendor; `vos_tasklet.c` is left out | `vos_tasklet_*` |
| perf time base | the counter of timer 0 | `nvt_get_time()` |

The prebuilt modules define `vk_semaphore` and `vk_spinlock_t` objects with
the vendor's sizes, so the containers keep them
([include/kwrap/semaphore.h](../include/kwrap/semaphore.h),
[spinlock.h](../include/kwrap/spinlock.h)). `vos_cpu.c` is NA51103's plus
the three NA51089 names. NA51103's names and the counters of its AArch64
build (`vos_{flag,sem,task}_max_cnt`, `_used_cnt`, `vos_task_should_stop`)
are exported too.

## Installing

Install `open_kwrap.ko` under its own name in place of the prebuilt
`novatek/hdal/kwrap.ko`, and load it by that name in `load_novatek`. The
prebuilt modules find it by its symbols.
