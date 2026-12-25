# open_kdrv_osg (vendor `kdrv_videoosg/kdrv_osg.ko`, v2.09.08)

Driver for the OSG engine (`osg@f0300000`, `"nvt,nvt_osg"`), which draws
graphics, masks and mosaics into YUV pictures in DDR. Its user on these
boards is `open_kflow_osg` (`osg_drv_ctl_put_job`, `kdrv_osg_get`).
Registers, list format, sequences:
[docs/osg.md](../docs/osg.md). API:
[`include/kdrv_videoosg/osg_drv_ctl.h`](../include/kdrv_videoosg/osg_drv_ctl.h)
(ported from the NA51068 SDK's GPL `osg_drv_ctl.h`, with this build's
layout). Load after `open_kwrap` (vendor script: `insmod kdrv_osg.ko`, no
parameters).

## Files

| File | |
|---|---|
| `osg_main.c` | platform driver, per-engine queue, link lists, interrupt, timeout, `/proc`, `/dev/kdrv_osg`, layout asserts |
| `osg_kdrv.c` | the handle interface `kdrv_osg_open/close/set/get/trigger` |
| `osg_logic.h` | host-buildable: register map, job checks, job → register writes, list commands, mosaic strips, rotation buffer size (`tests/kdrv_osg_test.c`) |

## Exported symbols

All 7 of the vendor module:

| Symbol | |
|---|---|
| `osg_drv_ctl_put_job(head)` | queue a head of job cfgs; `OSG_DRV_STS_OK` (7) or `OSG_DRV_STS_ERROR` (6, no callback): no head/callback, `num` not the list's length, no engine for `chip`/`eng`. Each cfg ends `DONE` (4) or `ERROR` (6, refused by the checks or failed in the engine), then `callback(head)` runs once, in process context |
| `osg_drv_uti_cal_rot_buf_size(fmt, w, h)` | rotation work buffer size (0 for an unknown format) |
| `kdrv_osg_open(chip, eng)` | handle `chip × engines + eng`, or -1 |
| `kdrv_osg_set(handle, id, p)` | `DST_IMG`, `GRAPH_CFG`/`MASK_CFG`/`MOSAIC_CFG` (the last one set is the job's operation), `GEN_NODE` (add a job), `FLUSH_NODE` (drop the last), `FLUSH_ALL_NODE`, `DONE_CB` |
| `kdrv_osg_get(handle, id, p)` | the same, `TRIG_STS` `{last trigger id, 1 while running}`, and `HW_INFO` (0x12340009, handle ignored): `{chips, engines, 0}` bytes |
| `kdrv_osg_trigger(handle, NULL)` | put the added jobs as one head; returns the trigger id (> 0) or -1; `DONE_CB(id, 0 or -1, 0)` when done |
| `kdrv_osg_close(handle)` | drops jobs not triggered |

## Job flow

Per engine a FIFO of heads. The cfgs of the head in front are checked
(`osg_cfg_check`), turned into one link list (a 32 KiB coherent buffer:
writes + fire command per job, mosaic windows split into strips) and
started by writing its address to `0x030`; the done interrupt (status
`0x070` written back) marks the listed cfgs `DONE` and starts the next
list of the head or the next head. Error status bits, or no interrupt
within 1 s, reset the engine (DMA off, wait, software reset, init
registers again) and fail the listed cfgs; the queue goes on.
Callbacks run from the IRQ thread or a work item, in order.
`fire_mode=0` runs every job by single fire (registers, GLB FIRE; the
rotation pass and blend pass of a rotated graphic as two fires).

## Module parameters

| Name | Default | |
|---|---|---|
| `fire_mode` | 1 | 1 link list, 0 single fire |
| `mod_init` | 1 | accepted; the driver always initialises |
| `debug_level` | 2 | 0 silent, 1 errors, 3 info, 5 every register write |
| `graphic_blend_opt` | 1 | `0x0AC` bit 8 at init |
| `graphic_drop` | 0 | GLB bit 5 of every job |
| `gating_en` | 1 | clock off while idle |

## Device node, /proc

- `/dev/kdrv_osg` (misc): kept for the node; its ioctl returns 0, as the
  vendor's.
- `/proc/kdrv_osg/`: `version`; `info` (mode, queue, counters: heads put
  and called back, lists fired, interrupts, engine errors, timeouts, jobs
  done/failed); `cmd` (`echo r reg <off>` → kernel log, `echo w reg <off>
  <val>`); `help`; `dbg_level`. The vendor's other entries (`ctl`, `ll`,
  `eng`, `ts`, `dbg_info`, `dbg_log`, `gating_en`, its built-in pattern
  tests reading files) are not implemented.

## Differences from the vendor driver

- One list per engine at a time instead of the vendor's pool of list
  blocks and per-chip/engine tasklets; a head larger than a list runs as
  several lists.
- Cfgs are checked when queued; a bad one fails alone (`ERROR`) and the
  others run. When `put_job` returns `ERROR` there is never a callback (the
  vendor called the callback *and* returned `ERROR` when the chip/engine
  was out of range, so a caller could complete a job twice).
- A stuck engine is reset after 1 s (the vendor waited forever).
- GLB is built from the value written at init instead of read back from
  the engine (same result; fire bits never carried over).
- Only chip 0 (engines by `device-id`, up to 2); the PCIe/multi-chip
  address translation of the vendor (`osg_drv_uti_pcie_*`, identity on
  these boards) is not there.
- The handle interface is written from the SDK header's description; no
  module on these boards uses more than `HW_INFO`.

## Tested

`tests/kdrv_osg_test.c` (host): checks, register programming of every
operation, list encoding against a register file, mosaic strips, sizes.
`tests/osg_selftest` in qemu-bench (`nt98331`, the fixed `nvt-osg`
of qemu-bench `ac86d36`): jobs of all three kinds complete through the
interrupt with the last job's registers as programmed, every job of a
list runs; masks are read back from the picture (opaque, half
transparent, hollow, Y and CbCr of a 4:2:0 target); rotation buffer and
mode; partial failure; refused heads; the handle interface. With
`fire_mode=0` the same mask checks by single fire. Graphics and mosaics
read back from the picture (qemu-bench `novatek-wb-osg`): ARGB1555 with
its two alpha steps and the colour key, ARGB8888's alpha, a 4-bit palette
picture, the colours through the driver's CST0..2, 8x8 mosaic averages;
through kflow_osg, a graphic window and a mosaic window over a mask. Not
testable there: the error/reset and timeout paths (the model never fails
or stalls), MB targets and the rotation pass's pixels (an SCE target is
drawn as the plain picture).
