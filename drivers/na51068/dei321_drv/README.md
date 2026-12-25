# open_dei321_drv (vendor `hdal/kdrv_videoprocess/dei321/dei321_drv.ko` 0.3.7)

The driver of NA51068's DEI321 deinterlacer (`dei321@fd800000`,
`"nvt,dei321"`, SPI 18, clocks `dei_mclk` from `pll1` and `dei_aclk`). Its
only user is [open_kflow_di](../kflow_di/). Registers, list format and the
flow: [docs/dei321.md](../docs/dei321.md).

Load (DVRs and NVR, not AHB88N04R-LM): `insmod open_dei321_drv.ko`, after
the capture and VPE modules, before `open_kflow_di`.

## Files

| File | |
|---|---|
| `dei321_main.c` | platform driver, queue, list blocks in coherent memory, interrupt (thread), watchdog, clocks, export, `/proc/kdrv_dei321` |
| `dei321_logic.h` | host-buildable: the register field tables, the formats from the job types, a job's list commands, linking, utilization (tested by `tests/dei321_test.c`) |
| [`include/kdrv_videoprocess/dei321_drv.h`](../include/kdrv_videoprocess/dei321_drv.h) | the job interface (the SDK's GPL header, offsets checked against the vendor binary) |

## How it works

`kdrv_dei321_trigger(handle, job_list)` queues a list of
`struct dei321_config_s` and returns 0; it may be called in atomic
context. When the engine is idle the next list is built: per job the
driver's own format fields (from `src_type`, `ref_type`, `des_type`), then
57 register writes in the vendor's order, the jobs joined by "next"
commands and the last one ending the list; STATUS cleared, `0x180` = the
list, CTRL bit 31. The interrupt (STATUS bits 0 and 2) completes the list
in the interrupt thread: every job `STATUS_DONE`, then `callback(job_list)`,
then the next list.

## Exported symbols

`kdrv_dei321_trigger`, the vendor's only export (the SDK header declares
`_get`, `_set`, `_open`, `_close` too; the vendor module does not have
them).

## /proc/kdrv_dei321

As the vendor's: `version` (`dei321 drv version: 0.3.7`), `reg` (the last
list address; writes accepted), `gating_en` (1: clocks off when idle, the
default; 0: always on), `util` (busy percent of the last 5-second window).
With the parameter `dbg=1`, `util` also shows list counters and every fire
is logged.

## Tested

Host: `tests/dei321_test.c` (the vendor's list for an every-field job, the
format table, a kflow_di job, linking, utilization, the ARM layout).
qemu-bench (`nt98323` / `nt98321` with the DEI321 model,
`na51068-vp-di-models`): `tests/di_selftest` -- single, three-job and
burst lists, every callback once, statuses, the woven pixels; the lists
recorded with `-global nvt-engine.trace=on` are the vendor's command for
command (but `0x0C8`, below). Load and unload under the boards'
parameters (AHB80N16T-LM-V2, AHB80N04R-MH on `nt98321`, NBD80N32RA-KL).

## Differences from the vendor module

- `0x0C8`: the vendor's field table puts the five FCS fields at the same
  bits [11:8]; NA51103's layout of the register is used. kflow_di never
  sets them (0 either way).
- An engine error (STATUS bits 1/3) or no interrupt within a second ends
  the list with `STATUS_FIRE_FAIL` (the vendor reported `STATUS_DONE`
  after an error and had no timeout). The vendor's reset writes after an
  error are kept.
- Lists of up to 128 jobs (the vendor: five 8 KiB blocks, four jobs per
  list, a fifth refused with a log line); a longer list fails with
  `STATUS_PARAM_FAIL` and is called back.
- The callback runs in the interrupt thread, not the hard handler.
- At unload the list on the engine is waited for and queued lists are
  called back with `STATUS_FIRE_FAIL`.
- Clocks missing from the kernel's table are a warning, not a load
  failure.
