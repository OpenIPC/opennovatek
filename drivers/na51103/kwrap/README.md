# open_kwrap (vendor `kwrap.ko`)

The VOS ("vendor OS") kernel wrapper every HDAL module links against:
tasks, event flags, semaphores, spinlock and semaphore containers,
tasklets, file access, contiguous memory and cache maintenance (on the
kernel's `fmem`), performance marks, character device numbers, a bounded
`sscanf`, debug helpers, and `/dev/nvt_vos`, through which the user-space
HDAL library shares flags and semaphores with the kernel.

Load first, with no parameters (`insmod open_kwrap.ko`). Prototypes and
types are in [`include/kwrap/`](../include/kwrap/), under the SDK header
names.

## Exported symbols

All 90 exports of the vendor module, same names and argument conventions:

| Area | Symbols |
|---|---|
| tasks | `vos_task_create` `vos_task_destroy` `vos_task_enter` `vos_task_return` `vos_task_resume` `vos_task_set_priority` `vos_task_get_handle` `vos_task_get_tid` `vos_task_get_name` `vos_task_chk_hdl_valid` `vos_task_dump` `vos_task_dump_by_tskhdl` `vos_task_delay_ms` |
| tasklets | `vos_tasklet_init` `vos_tasklet_schedule` `vos_tasklet_hi_schedule` `vos_tasklet_kill` |
| flags | `vos_flag_create` `vos_flag_destroy` `vos_flag_set` `vos_flag_clr` `vos_flag_wait` `vos_flag_wait_timeout` `vos_flag_wait_interruptible` `vos_flag_chk` `vos_flag_get_name` `vos_flag_dump` |
| semaphores | `vos_sem_create` `vos_sem_destroy` `vos_sem_wait` `vos_sem_wait_timeout` `vos_sem_wait_interruptible` `vos_sem_sig` `vos_sem_get_name` `vos_sem_dump` `vk_sema_init` `vk_down` `vk_down_interruptible` `vk_down_killable` `vk_down_trylock` `vk_down_timeout` `vk_up` |
| spinlocks | `vk_spin_lock_init` `_vk_raw_spin_lock_irqsave` `_vk_raw_spin_lock_irqsave_nested` `vk_spin_unlock_irqrestore` `vk_spin_lock` `vk_spin_unlock` `vk_spin_lock_bh` `vk_spin_unlock_bh` `vk_spin_lock_irq` `vk_spin_unlock_irq` `vk_spin_dump_list` |
| files | `vos_file_open` `vos_file_read` `vos_file_write` `vos_file_lseek` `vos_file_fsync` `vos_file_fstat` `vos_file_stat` `vos_file_close` |
| memory | `vos_mem_init_info` `vos_mem_alloc_cma` `vos_mem_release_cma` `vos_mem_alloc_contiguous` `vos_mem_release_contiguous` |
| cache | `vos_cpu_get_phy_addr` `vos_cpu_dcache_sync` `vos_cpu_dcache_sync_vb` `vos_cpu_dcache_sync_by_cpu` |
| perf | `vos_perf_mark` `vos_perf_duration` `vos_perf_list_mark` `vos_perf_list_reset` `vos_perf_list_dump` |
| chrdev | `vos_alloc_chrdev_region` `vos_unregister_chrdev_region` `vos_icdev` `vos_irdev` |
| util | `vos_util_msec_to_tick` `vos_util_delay_ms` `vos_util_delay_us` `vos_util_delay_us_polling` |
| libc | `sscanf_s` `vsscanf_s` |
| debug | `vos_debug_halt` `debug_dumpmem` `debug_dumpmem2file` `debug_kmsg` `debug_kmsg_register` |

### Semantics worth knowing

- **Object ids.** Flags and semaphores are small integers 1..max-1 into
  fixed tables (`max_flag_count`, `max_sem_count`), shared by kernel code
  and user space. Ids are handed out round robin, so a destroyed id is not
  reused at once. Bad ids give `E_ID` (flags) or -1 (semaphores).
- **Flag waits.** `TWF_ANDW` (all bits) or `TWF_ORW` (any); `TWF_CLR`
  clears all waited bits on success; `*p_flgptn` gets `pattern & waiptn`.
  `vos_flag_wait` and `_timeout` ignore signals (they sleep in `TASK_IDLE`,
  so they do not count as load); `_interruptible` returns `E_RLWAI` on a
  signal; `_timeout` returns `E_TMOUT`, with 0 meaning poll and -1 forever.
  Destroying a flag wakes its waiters with `E_DLT` (the vendor zeroed the
  cell under them).
- **Semaphores.** `vos_sem_wait*` return 0, `E_TMOUT`, `E_RLWAI` or -1. A
  destroyed semaphore with sleepers keeps its slot until they are gone, and
  `vos_sem_sig` still releases them.
- **Tasks.** `vos_task_create` makes a stopped kthread (`vos_task_resume`
  starts it); priority 0 leaves SCHED_NORMAL, 1..30 give SCHED_RR 98..69.
  `vos_task_destroy` stops the thread unless it has already left through
  `vos_task_return`. The handle is the `struct task_struct *`.
- **Containers.** `vk_spinlock_t` is 96 bytes and `struct vk_semaphore`
  128 bytes, as in the vendor build; zeroed (statically defined) ones are
  set up on first use. `struct vos_tasklet_struct` is the kernel's
  `struct tasklet_struct` (24 bytes on 5.10, it was 20 on 4.19).
- **Memory.** `struct vos_mem_info_t` has the layout of the kernel's
  `struct nvt_fmem_mem_info_t` and is passed straight to `fmem_*`.
  `vos_mem_alloc_contiguous` uses CMA area 0 if the kernel has one, else
  the page allocator.
- **Cache.** Directions 4..6 are 0..2 without alignment checks.
  `vos_cpu_dcache_sync_by_cpu` works (`fmem_dcache_sync_on`); the vendor
  always returned -1.
- **chrdev.** All `vos_alloc_chrdev_region` callers share one dynamic major
  and get consecutive minors (`nvt_vos` takes minor 0). The vendor's
  optional `/hd_devnum` device-tree node (fixed numbers) is not read; the
  boards' device trees do not have it.
- **Perf.** Ticks are microseconds of SoC timer 0 (`nvt_get_time()`); the
  list holds 32 marks.
- **sscanf_s.** `%s` and `%c` take a buffer and its size, `%[` only the
  buffer and so needs a field width (without one the scan stops); see
  `include/kwrap/stdio.h`.
- **debug_kmsg** calls the registered hook as `hook("%s", text)`.
- **vos_debug_halt** calls `kernel_halt()`.

## /dev/nvt_vos

Character device, minor 0 of the shared HDAL major, class `nvt_vos`.
Structures and numbers in [`include/kwrap/vos_ioctl.h`](../include/kwrap/vos_ioctl.h);
magic `'V'`.

| Nr | Command | Value | Argument | Notes |
|---|---|---|---|---|
| 0 | `VOS_FLAG_IOCMD_CREATE` | 0x40405600 | `VOS_FLAG_IOARG` (64) | in: `init_pattern.iflgptn`, `name`; out: `id` |
| 1 | `VOS_FLAG_IOCMD_SET` | 0x40405601 | | `id`, `bits` |
| 2 | `VOS_FLAG_IOCMD_CLR` | 0x40405602 | | `id`, `bits` |
| 3 | `VOS_FLAG_IOCMD_WAIT` | 0xC0405603 | | `id`, `bits`, `mode`, `timeout_tick` (ms, -1), `interruptible`; out: `bits` |
| 4 | `VOS_FLAG_IOCMD_CHK` | 0xC0405604 | | out: `bits` = pattern & bits |
| 5 | `VOS_FLAG_IOCMD_DESTROY` | 0xC0405605 | | `id` |
| 10 | `VOS_SEM_IOCMD_CREATE` | 0x4030560A | `VOS_SEM_IOARG` (48) | `name`, `init_cnt`; out: `semid` |
| 11 | `VOS_SEM_IOCMD_WAIT` | 0x4030560B | | `semid`, `timeout_tick` (ms, -1), `interruptible` |
| 12 | `VOS_SEM_IOCMD_SIG` | 0x4030560C | | `semid` |
| 13 | `VOS_SEM_IOCMD_DESTROY` | 0x4030560D | | `semid` |
| 20 | `VOS_TASK_IOCMD_REG_N_RUN` | 0x40285614 | `VOS_TASK_IOARG_REG_N_RUN` (40) | binds `drv_task_id` to thread `tid`, sets its nice; -EPERM for another process's thread |
| 21 | `VOS_TASK_IOCMD_DESTROY` | 0x40085615 | `VOS_TASK_IOARG` (8) | frees the cell; out: `pthread_id` |
| 22 | `VOS_TASK_IOCMD_RETURN` | 0x40085616 | | frees the cell of `pthread_id` |
| 23 | `VOS_TASK_IOCMD_RESUME` | 0x40085617 | | stores `pthread_id` |
| 24 | `VOS_TASK_IOCMD_CONVERT_HDL` | 0x40085618 | | `pthread_id` 0: id → pthread; else pthread → id |
| 25 | `VOS_TASK_IOCMD_SET_UINFO` | 0x40245619 | `VOS_TASK_IOARG_UINFO` (36) | new cell; out: `drv_task_id` |
| 26 | `VOS_TASK_IOCMD_GET_UINFO` | 0x4024561A | | by `drv_task_id` |
| 27 | `VOS_TASK_IOCMD_SET_PRIORITY` | 0x4008561B | `VOS_TASK_IOARG_PRIORITY` (8) | nice = prio - 21 |
| 30 | `VOS_PERF_IOCMD_MARK` | 0x401C561E | `VOS_PERF_IOARG` (28) | out: `tick` |
| 31 | `VOS_PERF_IOCMD_LIST_MARK` | 0x401C561F | | `name`, `line_no`, `cus_val` |
| 32 | `VOS_PERF_IOCMD_LIST_DUMP` | 0x401C5620 | | to the kernel log |
| 33 | `VOS_PERF_IOCMD_LIST_RESET` | 0x401C5621 | | |
| 40 | `VOS_CPU_IOCMD_DCACHE_SYNC` | 0x40105628 | `VOS_CPU_IOARG` (16) | `vaddr`, `len`, `dir`, `is_vb` |
| 41 | `VOS_CPU_IOCMD_GET_PHY_ADDR` | 0x40085629 | `VOS_CPU_IOARG_VA_PA` (8) | out: `paddr` |
| 42 | `VOS_CPU_IOCMD_SYNC_CPU` | 0x4010562A | `VOS_CPU_IOARG_SYNC_CPU` (16) | |
| 50 | `VOS_DEBUG_IOCMD_HALT` | 0x40045632 | `VOS_DEBUG_IOARG` (4) | halts; needs CAP_SYS_BOOT here |

Task cells belong to the process that created them (SET_UINFO): REG_N_RUN,
DESTROY, RESUME and SET_PRIORITY on another process's cell, or REG_N_RUN on
another process's thread, need CAP_SYS_NICE; RETURN and CONVERT_HDL look up
`pthread_id` among the caller's own cells only.

Return values: 0; `-EFAULT`; the VOS error (`E_ID` -35, `E_PAR` -33)
as a negative errno; `E_TMOUT` (errno 85) when a timed wait expires;
`-ERESTARTSYS` (EINTR, or a restart) when an interruptible wait is
interrupted — the vendor returns the same.

What the Xiongmai `App` (Sofia) actually issues: the semaphore commands
10..13 only (its VOS library opens `/dev/nvt_vos` for `vos_sem_*`; waits
use `interruptible` = 1 and `timeout_tick` = -1, or a timeout with
`interruptible` = 0, and map errno 85/86 to `E_TMOUT`/`E_RLWAI`). The other
commands are implemented for the HDAL library API and the exerciser.

`tools/nvt_vos.c` exercises semaphores, flags (across processes), perf
marks, address translation and cache maintenance.

## /proc/nvt_vos

| File | |
|---|---|
| `flag` | in-use flags, pattern, waiting tasks |
| `sem` | in-use semaphores: count, initial count, sleepers, last owner |
| `task` | the task table (kernel and user tasks) |
| `help` | usage |
| `cmd` | write `tskcell`: task table to the kernel log |

## Module parameters

| Name | Default | |
|---|---|---|
| `max_flag_count` | 300 | flag table size, 2..1000 |
| `max_task_count` | 100 | task table size, 2..500 |
| `max_sem_count` | 999 | semaphore table size, 2..2000 |
| `rtos_{dev,cpu,file,flag,mem,perf,task,tasklet,sem,spinlock,util}_debug_level`, `vos_ioctl_debug_level` | 2 | 0 silent, 1 errors, 2 warnings, 5 trace |

## Not implemented

- `/proc/nvt_vos/cmd test_vos`: the vendor's built-in self test.
- `vk_spin_dump_list`: lock tracking (use lockdep).
- `/hd_devnum` device-tree numbering for `vos_alloc_chrdev_region`.
