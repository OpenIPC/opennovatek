# open_kflow_osg (vendor `kflow_videoosg/kflow_osg.ko`, v3.0.3.000)

The HDAL OSD flow module: keeps per-channel graphic and mask/mosaic
windows and colour tables set by user space through `/dev/kflow_osg`,
and draws them into pictures it gets as em jobs (entity type 0x41,
usr_proc's `usr_trigger_osg()`, in = out buffer) with the OSG engine
(`open_kdrv_osg`). Behaviour, window placement, ioctl table:
[docs/osg.md](../docs/osg.md). ABI:
[`include/kflow_videoosg/osg_ioctl.h`](../include/kflow_videoosg/osg_ioctl.h)
(ported from the NA51068 SDK's GPL `osg_ioctl.h`, checked against this
build: the init/uninit commands differ).

Load after `open_em`, `open_usr_proc` and `open_kdrv_osg`; the boards'
line is `insmod kflow_osg.ko max_pattern_width=1280 max_pattern_width=48
max_win=4` (AHB; NBD 2560/96): the second `max_pattern_width` overrides
the first and no height is given, so there is no rotation buffer — as
with the vendor module.

## Files

| File | |
|---|---|
| `osg_main.c` | module, em entity, job queue (ordered workqueue), engine jobs, settings, `/dev/kflow_osg`, `/proc`, ABI asserts |
| `osg_flow_logic.h` | host-buildable: job properties, picture sizes, alpha steps, alignment and rotation placement, window → engine job, window checks, hardware-limit tables, fd → channel (`tests/kflow_osg_test.c`) |

## em entity

`kflow_osg`, type 0x41, `max_chip_num` × `max_eng_num` × `max_minor_num`
(1 × 1 × 64) channels, clamped to the engines `open_kdrv_osg` reports.
`putjob` (called under em's spinlock) queues the chain; a work item reads
each job's properties (`src_fmt`, `src_bg_dim`, `osg_par_1` rotation) and
`in_buf.buf[0]`, builds one engine job per enabled window of the job's
channel (masks/mosaics, then graphics, each in index order) and puts them
as one head. Its callback sets `job->status` (`JOB_STATUS_FINISH` when
every window was drawn or there was none, else `JOB_STATUS_FAIL`); the
root's `callback` runs when every job of the chain is done. `stop(fd)`
fails the fd's jobs not yet handed to the engine.

## Exported symbols

| Symbol | |
|---|---|
| `osg_module_init(param)` | `NULL` or `{16, chip, eng, minor}`; registers the entity (done at load with `mod_init=1`); 0 if already done |
| `osg_module_uninit()` | deregisters, waits for jobs at the engine, frees the settings |
| `osg_module_set(cmd, arg)` | the SET ioctls (and init/uninit) with kernel pointers |
| `osg_module_get(cmd, arg)` | the GET ioctls with kernel pointers |

No module on these boards imports them.

## /dev/kflow_osg

All ioctls of the vendor module, numbers and sizes in
[docs/osg.md](../docs/osg.md#devkflow_osg-ioctls): SET/GET multi window,
SET/GET multi mask, SET/GET graph palette, colour-key and mask palette
tables, GET HW spec info and rotation, init (0x40044BCB, 16 bytes),
uninit (0x4BCC). Errors `-EFAULT` (bad argument, refused set, not
initialised), `-EINVAL` (unknown command).

In AArch64 the layouts are the vendor's AArch64 build's (3.0.5.000,
NBD80N36RA-KL-V3): the window lists' pointers and a graphic window's
`pa_addr` are pointer-wide, so the list headers are 16 bytes (SET/GET
multi window / mask `0xC0104B02` / `03` / `66` / `67`), a graphic window
72 bytes (mask windows stay 56) and init's number says 8 (`0x40084BCB`).
A graphic address past 4 GiB is refused (the engine's are 32 bits).
32-bit callers of the AArch64 kernel (CONFIG_COMPAT): the window list headers
(12 bytes) and graphic windows (56 bytes, `struct osg_window_info32_t`) are
converted both ways, mask windows copied as they are, init's 16 bytes read
through the 32-bit pointer; tables and HW spec are passed on.

## Module parameters

| Name | Type | Default | |
|---|---|---|---|
| `mod_init` | int | 1 | initialise at load |
| `max_chip_num`, `max_eng_num`, `max_minor_num` | short | 1, 1, 64 | channels |
| `max_win` | short | 384 | windows per channel and kind |
| `max_pattern_width`, `max_pattern_height` | uint | 0, 0 | rotation work buffer size (none if either is 0) |
| `target_img_fmt` | uint | 0 | graphic format the rotation buffer is sized for |
| `workbuf_num`, `max_ctl_job_num`, `max_vg_job_num` | short | 1, 3, 100 | accepted, not used (the vendor's pool sizes) |

## /proc/videograph/kflow_osg

`version`, `dump_info` (sizes, job counters, channels with windows),
`dbg_level`. The vendor's per-window dumps, job time stamps, memory
manager and proc-driven test entries are not implemented.

## Differences from the vendor module

- Jobs are processed in an ordered workqueue instead of the vendor's
  tasklets and fixed job pools; the window sets are copied per SET (no
  fixed `max_win` arrays per channel, no ioctl working-buffer semaphore).
- A channel with nothing to draw finishes its job at once (`FINISH`).
- GET returns the stored entries and zeros past them (the vendor copied
  `num` entries of its `max_win` array).
- Placement of a rotated graphic checks the picture height too (the
  vendor's centred cases could wrap below 0).
- No panic/printout notifiers (open_log hooks), no platform driver (the
  vendor registers one that never probes).

## Tested

`tests/kflow_osg_test.c` (host). In qemu-bench: `tools/osg_test` (all
ioctls through `/dev/kflow_osg`, 25 checks) and `tests/osg_selftest`
(windows set with `osg_module_set`, jobs through usr_proc and em,
synchronous and with a callback, drawn by the engine model: the mask,
the mosaic window over it (NA51068: under it, its drawing order) and the
graphic window read back from the picture; channel without windows; too
small picture fails).
