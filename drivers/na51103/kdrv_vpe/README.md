# open_kdrv_vpe (vendor `hdal/kdrv_videoprocess/vpe/kdrv_vpe.ko`, 1.00.02)

The driver of the NA51103 VPE, the scaler of the HDAL video graph
(`vpe@f0410000`, `"nvt,vpe"`, SPI 3, clock `f0410000.vpe`). Its only user
is `kflow_vpe` ([open_kflow_vpe](../kflow_vpe/)), which hands it groups of
jobs. Register map, link-list format and sources: [docs/vpe.md](../docs/vpe.md).

Load order (both boards): `insmod open_kdrv_vpe.ko`, after `open_usr_proc`
and before `open_kflow_vpe`.

## Files

| File | |
|---|---|
| `vpe_drv_main.c` | platform driver, queue, link list in coherent memory, interrupt, timeout, exports, `/dev/kdrv_vpe`, `/proc/kdrv_vpe` |
| `vpe_drv_logic.h` | host-buildable: register map, alignment tables, job checks, register values of a job, scaling factors, list encoding (tested by `tests/kdrv_vpe_test.c`) |
| [`include/kdrv_videoprocess/kdrv_vpe.h`](../include/kdrv_videoprocess/kdrv_vpe.h) | the job interface |

## How it works

`vpe_drv_ctl_put_job(head)` queues a group (`head->job[0..num-1]`); it may
be called in atomic context (em's putjob). Each job is checked (formats,
sizes 64..8192, the vendor's alignment tables, window inside the frame,
result region at least 64×64, TMNR buffers), split into columns of at
most 2048 source pixels, turned into register writes (source, processed
part, palette, sharpen, MRNR, TMNR, privacy masks, the four output
blocks, interrupt enable; then each column's registers) and encoded as a
link list in a DMA-coherent buffer, one segment per column joined by
"next" commands; the list address goes to 0x300 and CTRL bit 31 fires
it. The list-end interrupt (0x400 bit 2) schedules a tasklet, as the
vendor's driver, which completes the job and fires the next one; when a
group's last job is done its callback runs (from the tasklet, or a work
item for groups whose jobs were all refused; callbacks must not sleep). A refused job gets `VPE_DRV_STS_ERROR`, a job with no
interrupt within one second too (the fire bits are cleared and the engine
goes on), and queued groups get `VPE_DRV_STS_FLUSH` at unload.

One job per fire, as the vendor fires a group's jobs one after another.

## Exported symbols

All seven of the vendor's: `vpe_drv_ctl_put_job`, `vpe_drv_ctl_chk_col`
(the columns a job needs, 1..32, or -1 if it cannot run), `vpe_drv_ctl_log`
(a 256-entry event ring, dumped by `echo log > /proc/kdrv_vpe/cmd`),
`vpe_drv_eng_get_chip_num` (1), `vpe_drv_eng_get_eng_num` (1),
`vpe_drv_sca_get_src_align_tab` (4 entries), `vpe_drv_sca_get_dst_align_tab`
(5 entries). The structures behind them (`struct vpe_drv_job_head`,
`vpe_drv_job_cfg`, ...) follow the GPL header of the same driver family
in the NS02501 SDK (`k_driver/include/kdrv_videoprocess/vpe/vpe_drv_ctl.h`,
Novatek) with NA51103's fields; they are this pair's own ABI, so the
vendor's kflow_vpe cannot use this module (nor could it load on 5.10).

## Device, /proc, parameters

- `/dev/kdrv_vpe` (misc): every ioctl returns 0, as the vendor's
  `vpe_drv_module_ioctl`.
- `/proc/kdrv_vpe/cmd`: read for help and counters; write `ver`,
  `dump_info` (registers and queue to the kernel log), `log`, `dbg <0|1>`.
- `/proc/kdrv_vpe/utilization`: `chip eng usage fps` since the last read.
- `/proc/kdrv_vpe/gating_en`: accepted and shown; the clock stays on.
- `vpe_drv_max_job_queue_num` (short, 20): groups in the queue;
  `mod_init` (int, 1): 0 makes `put_job` refuse everything. `dbg` (own).

## Not implemented, or not verified

- The column split is this driver's own (equal window parts, a margin
  growing with the ratio); jobs of more than one column need a single
  output without scaler crop; turned, a column is at most 512 wide in
  the turned picture. Flips and rotation are given to the engine as the
  vendor's `vpe_eng_column_sca_config` does: the crop, the scaler crops
  and the columns in the turned / flipped picture (an H flip's crop x is
  W − (x + w)), the masks' lines moved with them. Column pixels were
  checked against qemu-bench's column model only, which ignores the
  phase and steps.
- TMNR reference write (the engine writing its filtered picture as the
  next reference) is supported by the job structure but kflow does not
  use it; the motion map output is programmed but not read by anyone.
- The stage order (0x3C0/0x3C4) is written in every job: without MRNR,
  TMNR or sharpen as the vendor writes it (0x00FFFFFF, 0; left at its
  reset value 0 the engine stalls in the first job on an NT98332 board);
  with them in the order MRNR, TMNR, sharpen, which follows the vendor's
  code for the default pipe mode but has not run on silicon. The per-fd
  pipe mode is not passed down. MRNR edge detection and the
  motion-detection windows (0x80C/0x81C) are not programmed.
- A list given up on (1 s) resets the engine: CTRL [0], and from the
  second in a row also its reset line in the clock controller.
- Everything beyond plain scale/fill (sharpen, MRNR, TMNR, masks, flip,
  rotation, range conversion, UV swap, outputs 1..3) is programmed from
  the documented registers but could not be tried: the model does none
  of it.
- The "tc crop" (+0x40, and +0x64 per column) is the whole result, as
  in the vendor's lists; left at 0 the engine ends every job on silicon
  without writing a pixel (qemu-bench ignores it).
- Each column's writes go into the list in ascending register order, one
  per register, as the vendor emits them.
- What a format-0 job without a source does on silicon (the fill job)
  is taken from qemu-bench's model; see docs/vpe.md.
- Clock gating, the vendor's panic/printout notifiers and its timestamp
  and perf logs.

## Deliberate differences

- A group with an error is still completed (callback with
  `VPE_DRV_STS_ERROR`); the vendor printed and dropped it.
- The event log is printed to the kernel log instead of being written to
  a file.
