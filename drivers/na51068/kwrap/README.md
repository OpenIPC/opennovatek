# open_kwrap (vendor `vos/kwrap/kwrap.ko`, NA51068)

The VOS kernel wrapper: semaphores, flags, tasks, spinlocks, files, perf
marks, cache maintenance and contiguous memory for the HDAL modules, and
`/dev/nvt_vos` for the user-space VOS library. Everything but the memory
calls is NA51103's open_kwrap ([../../na51103/kwrap/](../../na51103/kwrap/)),
compiled here through wrappers; read its README for the interface.

## Same as NA51103

- `/dev/nvt_vos`: the `VOS_*_IOCMD_*` numbers and argument layouts are the
  same on both chips (NA51068 SDK `vos/drivers/source/include/vos_ioctl.h`).
- `/proc/nvt_vos/*`, the module parameters (`max_flag_count`,
  `max_task_count`, `max_sem_count`, `rtos_*_debug_level`,
  `vos_ioctl_debug_level`).
- All 84 exports of the NA51068 vendor module.

## Different on NA51068

| | NA51068 | NA51103 |
|---|---|---|
| contiguous memory | `vos_mem_init_cma_info`, `vos_mem_alloc_from_cma`, `vos_mem_release_from_cma` (CMA area 0) | `vos_mem_init_info`, `vos_mem_alloc_cma`/`_contiguous`, `vos_mem_release_cma`/`_contiguous` |
| kernel fmem | `<mach/fmem.h>`: CMA only, `fmem_dcache_sync_by_cpu()` | `<linux/soc/nvt/fmem.h>`: CMA or kernel pages, `fmem_dcache_sync_on()` |
| tasklets | not exported by the vendor; `vos_tasklet.c` is left out | `vos_tasklet_*` (5.10 `tasklet_struct` layout) |
| perf time base | `get_nvt_jiffies_us()` | `nvt_get_time()` |

`vos_cpu.c` is NA51103's plus the three NA51068 names; NA51103's names are
exported too (CMA area 0; the "contiguous" calls have no kernel-page
fallback here), so shared modules link. The fmem and time differences are
absorbed by [include/linux/soc/nvt/fmem.h](../include/linux/soc/nvt/fmem.h)
and [nvt-info.h](../include/linux/soc/nvt/nvt-info.h).

## Tests

NA51103's `tests/kwrap_test.c` covers the shared logic. In QEMU
(`tests/qemu-smoke.sh`) the module loads and unloads, and the NA51103
`tools/nvt_vos` exerciser (semaphores, flags, perf marks) passes against it.
