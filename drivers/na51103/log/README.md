# open_log (vendor `log.ko`, hdal/comm/util)

The videograph debug core every HDAL flow module links against:

- `printm()`: a ring buffer of tagged log lines (`log_ksize` KiB), saved
  to a file or printed when something goes wrong (`damnit()`), on request
  (`dumplog()`, reading `/proc/videograph/dumplog`), with notifier hooks
  the modules use to print their state first and a user script
  (`crash_notify`) run after a `damnit()`;
- the `/proc/videograph` and `/proc/hdal` trees and `/dev/log_vg`, through
  which the HDAL user library logs and shows its own messages;
- `util_*`: the fd → name/bindfd/vch/pch table of the videograph entities;
- `vg_*`: recursive spinlock and semaphore, thread-backed timer, hrtimer
  wrapper, DMA copy/fill, DDR id lookups.

Headers: [`include/comm/log.h`](../include/comm/log.h) and
[`include/comm/util/`](../include/comm/util/) (`info.h`, `vg_lock.h`,
`vg_semaphore.h`, `vg_timer.h`, `vg_memcpy.h`), under the SDK's names.

Load after `open_kwrap`, `open_kdrv_hwcopy`, `open_nvt_dmasys` and
`open_nvt_drv_sys`, as in the boards' load scripts (`Load_NT98331` on the
AHB board passes `log_ksize=64`, `Load_NT98332` on NBD `log_ksize=4096`):

    insmod open_log.ko log_ksize=64 crash_notify=/mnt/mtd/crash.sh

## Module parameters

| Name | Type | Default | |
|---|---|---|---|
| `log_ksize` | uint | 1024 | ring size in KiB (vmalloc'ed, any size) |
| `crash_notify` | charp | `/mnt/mtd/crash.sh` | run as `/bin/sh <script>` after a `damnit()` (empty: none) |
| `mode` | uint | 0 | -1 printm off, 0 save to file, 1 print to the console, 2 printk every line (nothing kept), 3 save to file without the printout hooks; also `/proc/videograph/mode` |
| `feature` | uint | 0 | bit 0: busy-loop detection (more than 500 × BogoMIPS printm calls in 5 s dumps the log to the console and panics); bit 1: `[<cpu><I/i>]` (IRQs on/off) in each line |

## Exported symbols

All 61 of the vendor module.

| Area | Symbols |
|---|---|
| log | `printm` `master_print` `damnit` `dumplog` `dumpbuf_pa` `dumpbuf_va` `register_version` `get_cpu_state` `pa2ddrid` |
| notifiers | `register_panic_notifier` `unregister_panic_notifier` `register_printout_notifier` `unregister_printout_notifier` `register_master_print_notifier` `register_hdal_proc_notifier` `register_hdal_flow_notifier` `register_gmlib_flow_notifier` |
| entities | `util_set_{graph_type,bindfd,name,vch,pch}_by_fd` `util_get_{graph_type,bindfd,vch,pch,name}_by_fd` `util_get_{fd,graph_type,bindfd,vch,pch}_by_name` `util_get_name_by_{bindfd,vch,pch}` `util_get_fd_by_bindfd` `util_find_vg_info_item_by_fd` `util_del_info_by_fd` `util_is_file_exist` |
| locks | `__vg_raw_lock_init` `__vg_raw_lock` `__vg_raw_unlock` `vg_semaphore_init` `vg_semaphore_exit` `vg_semaphore_down` `vg_semaphore_up` `vg_sema_init` `vg_sema_down` `vg_sema_up` `vg_down_timeout` |
| timers | `vg_timer_init` `vg_timer_exit` `vg_timer_start` `vg_timer_cancel` `vg_timer_set_nice` `vg_hrtimer_init` `vg_hrtimer_start` `vg_hrtimer_cancel` |
| memory | `vg_memcpy` `vg_memset` `vg_ddr_to_chip` |

`util_del_vg_info_item` is declared in `info.h` but, as in the vendor
module, not exported.

### Semantics worth knowing

- **printm** line: `[tttt][MO]text`, `tttt` = low 16 bits of
  `get_nvt_jiffies()` (ms) in hex, `MO` the two-character module tag
  (other lengths: an error and `00`). Any context. Lines are dropped while
  the writer is saving the ring.
- **damnit(tag)**: logs `###Error### damnit videograph v<ver> ...` and the
  boot/now times, dumps the stack, runs the printout and panic hooks (each
  with argument 0) and `crash_notify`, then saves the log. Only the first
  `damnit()` or `dumplog()` of a boot saves it ("Log exists and skip
  dumplog"). It does not stop the system. Usable in atomic context.
- **Saving**: modes 0 and 3 write `<dir>/log.txt` (`<dir>` default
  `/mnt/nfs`, set by writing `/proc/videograph/dumplog`), oldest line
  first; mode 1 prints the ring with `printk`. The hooks have 3 s.
- **dumpbuf_va(ddr, va, size, file, dir)** writes a kernel buffer to
  `<dir>/<file>` (`buffer.dat` if `file` is empty) from the writer thread;
  the buffer must stay valid until then. **dumpbuf_pa(info, n, dir)** copies
  up to 10 physical buffers (each rounded up to 16 bytes, all together at
  most `log_ksize` KiB) at call time and writes them the same way.
- **Single hooks** (`register_master_print/hdal_proc/hdal_flow/gmlib_flow
  _notifier`): 1, or -1 if a different one is registered. Their int
  argument carries a `char *` for master_print, hdal_proc and gmlib_flow.
  Open extension: registering the same function again is accepted and
  NULL clears the hook (the vendor had no way to remove one, so a module
  reload failed to register).
- **util_*** see [`info.h`](../include/comm/util/info.h). A set on fd 0
  logs an error and calls `damnit("VG")`, as the vendor does.
- **vg_spinlock_t**: recursive for its owner task; a bad magic or an
  unlock by a non-owner panics (vendor behaviour). Open fix: a lock taken
  with `vg_spin_lock_irq()` and released with `vg_spin_unlock()` (the
  header has no `_unlock_irq`) re-enables interrupts; the vendor left them
  off.
- **vg_semaphore_t**: `vg_semaphore_*` is a recursive mutex for up to 20
  tasks; `vg_sema_*` and `vg_down_timeout(ms)` the plain semaphore inside.
- **vg_timer_t**: `vg_timer_start(t, ms, func, data)` runs `func(data)` in
  the timer's own thread `gm_<name>` after `ms` (0: now, > 10000: error and
  `damnit`); a pending timer keeps its expiry. `vg_timer_exit()` may be
  called from `func`. The layouts of `vg_timer_t`, `vg_semaphore_t` and
  `vg_spinlock_t` are those of the SDK headers (embedded by callers).
- **vg_memcpy/vg_memset**: `nvtmem_dma_memcpy/memset`; sizes multiple of
  4; memset only DDR 0.
- **pa2ddrid(pa)**: the ddr id of this chip's bank holding `pa`, else -1
  and a diagnostic. **vg_ddr_to_chip(ddr)**: the bank's chip, else -1.
- **get_cpu_state()**: the "threadmon" thread sleeps 100 ms at a time; 1
  if a wake-up was more than threshold + 100 ms late, 2 if more than
  2 × (threshold + 50) ms, 0 again after as many punctual ones. Threshold
  20 ms, `/proc/videograph/debug/thread_realtime_test`.

## /dev/log_vg

Misc device, dynamic minor. `Sofia`/`App` opens it (its HDAL library's
`printm` path and version setup). Commands are plain numbers:

| Command | Value | Argument | |
|---|---|---|---|
| `IOCTL_PRINTM` | 0x9969 | `char[]` | `printm("UR", "(<pid>)%s")`; the vendor copies 40 bytes, the open driver up to 255 characters |
| `IOCTL_PRINTM_WITH_PANIC` | 0x9970 | `char[]` | the same, then `damnit("UR")` |
| `IOCTL_SET_HDAL_VERSION` | 0x9971 | `u32` in | shown by `/proc/hdal/version` as `v%x.%02x.%03x` of bits [23:20], [19:12], [11:0] |
| `IOCTL_SET_IMPL_VERSION` | 0x9972 | `u32` in | the same, "IMPL" line |
| `IOCTL_GET_HDAL_DBGMODE` | 0x9973 | `u32` out | the `/proc/hdal/flow` mask (`FLOW_*_FLAG`, default `FLOW_ERR_FLAG`) |

Other commands: `-ENOTTY` (vendor: `-EFAULT`).

`mmap` maps the 0x78000-byte message area the library writes its own
texts and rings into (layout in `log.h`, `LOG_SHM_*`):

| Offset | | Read by |
|---|---|---|
| 0x00000 | gmlib setting text (NUL-terminated) | `/proc/videograph/gmlib_setting` |
| 0x18000 | gmlib flow ring | `/proc/videograph/gmlib_flow` |
| 0x38000 | gmlib error ring | `/proc/videograph/gmlib_err` |
| 0x40000 | hdal setting text | `/proc/hdal/setting` |
| 0x58000 | hdal flow ring (≤ 0x1fff0 bytes) | `/proc/hdal/flow` |

A ring is `{ u32 len; u32; u32 wrap; u32; }` then the text: `data[wrap..len)`
then `data[0..wrap)` when `wrap` is nonzero. The open driver maps it
cacheable (the vendor: write-combined while the kernel read it through a
cached mapping).

## /proc

| File | Read | Write |
|---|---|---|
| `videograph/mode` | `Debug Mode %d (...)` | the mode |
| `videograph/dumplog` | saves the log now (returns once written; the vendor returned at once) | the directory for `log.txt` and buffer dumps (≤ 60 chars) |
| `videograph/gmlib_setting`, `gmlib_err` | the mmap area texts | |
| `videograph/gmlib_flow` | the ring; with the flag `0` it prints usage and empties the ring | the flag (≤ 10 chars), passed to the gmlib_flow hook |
| `videograph/bindfd_all` | entity table by graph type (Liveview/Playback, Encode, Audio) | |
| `videograph/debug/entity_by_{name,hdal_path,fd,pch}` | | a name or a hex value: matching entities to the kernel log |
| `videograph/debug/affinity` | usage | `<irq> <cpu>`: IRQ affinity |
| `videograph/debug/delay_non_preemptive` | usage | `<ms>`: busy-wait with preemption off (≤ 10000) |
| `videograph/debug/delay_irq_disabled` | usage | `<ms>`: busy-wait with IRQs off (≤ 10000) |
| `videograph/debug/thread_realtime_test` | `CPU:<state> threshold:<ms>` | the threshold |
| `hdal/setting` | usage, then the library's answer at 0x40000 (the hdal_proc hook is called with the last command and given 300 ms) | a command (≤ 63 chars) |
| `hdal/flow` | the hdal flow ring, the mask as `"err""videocap"...` and usage | keywords: `dis` (mask = disable, clear the ring), `all` (everything but disable, clear), `err` and the module names toggle a bit (and clear `dis`), `chkmem`, `bs_parser` toggle; then the hdal_flow hook gets the mask |
| `hdal/version` | the two version lines | |

The flow and entity modules (em, gs, ms, vpd, usr_proc) add their own
directories under `/proc/videograph`.

## 4.19 → 5.10

- `kallsyms_lookup_name("__irq_set_affinity")` (affinity file) is
  `irq_set_affinity_hint()`.
- File writes use `kernel_write()` without `set_fs()`; the log and buffers
  are written from the `log_thread` kthread.
- `call_usermodehelper()` with `UMH_WAIT_PROC` as before; timers use
  `timer_setup()`, `/proc` `proc_ops`.
- The vendor computed physical addresses as `va - 0x80000000` to DMA
  buffers into its log ring; the open driver copies physical buffers with
  `memremap()` into a separate staging buffer and leaves the log intact
  (the vendor's `dumpbuf_pa` overwrote it).
- Build date/time strings (`__DATE__`) are replaced by `open source` for
  reproducible builds.

## Not implemented / differences

- The log file is truncated before writing (the vendor rewrote it in
  place) and created 0644 (vendor 0777).
- The `[LOG]` messages of the writer go through `pr_info`.
- `/proc/videograph/debug/delay_*` cap the delay at 10 s.

`tools/log_vg.c` exercises the ioctls, the mmap rings through `/proc`,
`/proc/hdal/flow`, `/proc/hdal/version`, the mode file, and `dumplog`.
