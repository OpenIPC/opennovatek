# open_kdrv_ssca (vendor `kdrv_gfx2d/ssca/kdrv_ssca.ko`)

Driver for the SSCA 2D scaler (`ssca@f0310000`, `"nvt,ssca"`, SPI 74):
scaling and colour conversion between Y8, the four packed 4:2:2 orders,
NV12/NV21 and ARGB8888/1555, and integral images of Y8 pictures. Its
only user is `open_kflow_gfx` (`hd_gfx_scale()` in user space, which the
stock App uses for its JPEG OSD title). Registers, list format and job
flow: [docs/gfx2d.md](../docs/gfx2d.md#ssca). Job structures:
[`include/kdrv_gfx2d/kdrv_ssca.h`](../include/kdrv_gfx2d/kdrv_ssca.h).

Load after `open_kwrap.ko`, `open_nvt_drv_sys.ko` and `open_log.ko`, as
`Load_NT98331` does (`insmod kdrv_ssca.ko`, no parameters).

## Exported symbols

The vendor module's three:

| Symbol | |
|---|---|
| `ssca_drv_eng_get_chip_num()` | 1 |
| `ssca_drv_eng_get_eng_num()` | 1 |
| `ssca_drv_ctl_put_job(head)` | queue a job; 7 (`GFX2D_PUT_JOB_OK`) or 6 |

A job is a `struct gfx2d_job_head` (0x28 bytes: chip, engine, id,
`job_num`, the list of configurations, the callback) with `job_num`
`struct ssca_job_cfg` (0x4c bytes: operation, input and output
picture, status). `put_job` returns at once; a worker runs the
configurations one after the other, sets each one's status to 4 (done)
or 6 (error) and then calls `callback(head)`. When `put_job` refuses a
job (no callback: nothing is called; wrong `job_num`, no engine, queue
of `max_job_queue_num` full) every configuration gets 6 and the
callback runs before it returns 6, as the vendor's
`ssca_drv_ctl_put_job_err` does.

Each configuration is checked (formats, alignment, 4..4096 pixels, 16x
at most either way, addresses, line offsets) and becomes a link list:
one register set per input stripe (pictures wider than 1024 pixels are
cut into up to five 1024- or 896-pixel stripes overlapping by 64),
chained with "next" commands, ended by an end command. The list-end
interrupt completes it; after 1 s the list is stopped and the engine
reset, and the configuration gets 6.

## Device node, /proc

`/dev/kdrv_ssca` (misc): registered as by the vendor; its ioctl does
nothing (returns 0).

`/proc/kdrv_ssca/`:

| File | |
|---|---|
| `cmd` | read: help. Write `ver`, `dump_info` (state and counters), `ll_list` (the last list), `r <off>`, `w <off> <val>`; output in the kernel log |
| `utilization` | `chip eng usage fps` since the last read |
| `gating_en` | `1`: clock off while idle (default 0) |

## Module parameters

| Name | Default | |
|---|---|---|
| `max_job_queue_num` (short) | 20 | jobs queued at most |
| `mod_init` (int) | 1 | 0: the engine is probed but takes no jobs |

## Not implemented / differences

- The vendor driver also has a single-job (register) mode and chains
  several configurations' lists; this one always uses one link list per
  configuration. The output dither (0x094) and `OUT_UV_*_OP_MODE` are
  left 0, as the vendor's scaling path leaves them.
- Stripes are planned from the scale factor (each stripe produces the
  output pixels whose taps lie inside it, an even count but for the last
  one, and starts its scaler at the first one's source position); the
  vendor's planner is not copied, but the lists come out the same: run
  through `tools/gfx_probe`, the 232 jobs the vendor's modules take give
  the vendor's list command for command (recorded with qemu-bench's
  engine trace, docs/gfx2d.md [P]): CTRL = 0 first, sizes, addresses,
  initial offset, rates, filter taps (13-row table), clamps (16..235 /
  16..240 for limited-range YUV), 0xFF weights, UV mode 2, both YUV
  types from the input picture, in register order.
- Jobs are checked before they reach the engine (the vendor checked
  while building the list and reported a bad configuration as an error
  of that configuration only; so does this one, without touching the
  engine).
- The `mm_info`, `job` and `dump ll buffer` debug commands of `cmd` are
  not there; panic / printout notifiers are not registered.
- Clock: the device tree's, else the one named after the device
  (`f0310000.ssca`); without one the engine is assumed clocked.

Sources: NA51068's `u_driver/source/2d_lib/ssca_reg.h` (Novatek GPL
SDK; register layout up to 0x94, checked against NA51103's
`kdrv_ssca.ko`), and the vendor module's behaviour (see docs/gfx2d.md).
