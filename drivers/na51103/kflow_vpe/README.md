# open_kflow_vpe (vendor `hdal/kflow_videoprocess/vpe/kflow_vpe.ko`, 1.0.11.000)

The scaler entity of the HDAL video graph: it registers with em as
`TYPE_VPE` (0x40, name `kflow_vpe`), turns em's jobs into
[open_kdrv_vpe](../kdrv_vpe/) jobs, and serves `/dev/kflow_vpe`, the
scaler/IQ settings the HDAL in `App` uses (`VPE_IOC_*`). Details, the
property mapping and the ioctl table: [docs/vpe.md](../docs/vpe.md).

Load (AHB):

    insmod open_kflow_vpe.ko mod_init=1 max_chip_num=1 max_eng_num=1 max_minor_num=255 max_total_cam_ch=18 sw_bal_mode=1

NBD's script passes `max_eng_num=2 max_md_lv_num=16 max_total_cam_ch=32`;
the two vendor builds have the same code (they differ in build date and
id only), see docs/vpe.md.

## Files

| File | |
|---|---|
| `vpe_flow_main.c` | module, em entity (putjob, stop), `/dev/kflow_vpe`, `/proc/kflow_vpe`, exports |
| `vpe_flow_logic.h` | host-buildable: em properties to a kdrv job, per-fd settings, fd index, hardware info, IQ defaults |
| `vpe_flow_ctl.h` | host-buildable: the ioctl commands on the settings |
| [`include/kflow_videoprocess/vpe_ioctl.h`](../include/kflow_videoprocess/vpe_ioctl.h) | the ioctl ABI (NA51068 SDK header, checked and corrected for NA51103) |

Both are tested by `tests/kflow_vpe_test.c`; `tests/vpe_selftest/` runs
jobs through em and kdrv in qemu-bench.

## Jobs

em calls `putjob(root)` (atomic context) for a chain of jobs (gs, or
usr_proc's `usr_trigger_vpe`/`usr_push_list_vpe`). Each job's input
properties (`src_fmt src_xy src_dim src_bg_dim src_type dst_fmt dst_xy
dst_dim dst_bg_dim vpe_feat hole_xy hole_dim flip_rot sub_yuv yuv_range
sub_bg_dim sub_yuv_frac`), its buffers (`in_buf.buf[0]`, the decoder's
reduced copy in `buf[1]`, `out_buf.buf[0]`) and the fd's settings make one
kdrv job; the chain is one kdrv group. When kdrv calls back, each job's
`status` is `JOB_STATUS_FINISH` or `JOB_STATUS_FAIL` and the root's em
callback runs. Chains that fail before kdrv (unknown format, flip with
rotation, no output buffer, kdrv queue full) are completed as failed from
a work item. A job with `src_fmt` 0 or no source buffer is a fill job:
the window is painted with the background palette entry (`vpe_feat`
[19:12], palette from `VPE_IOC_SET_PALETTE_INFO`, black by default).
`stop(fd)` returns 0: jobs already in kdrv complete on their own.

## /dev/kflow_vpe

The vendor's command set and sizes (table in docs/vpe.md), for both
widths: in AArch64 (NBD80N36RA-KL-V3) the numbers encode an 8-byte
pointer and the three structures with a buffer address (TMNR motion
buffer, scaler working buffer, pattern image) grow; buffers the engine
is given must end below 4 GiB (its DMA registers are 32 bits), else
-EINVAL. AArch32 callers on the AArch64 kernel (`compat_ioctl`): their
numbers are taken with the pointer size swapped and the three structures
converted. Settings are
kept per fd (index chip × engines × minors + engine × minors + minor of
the em fd) or globally (palette, scaler filter table, pattern images):

| Settings | Used in jobs |
|---|---|
| palette, `SCA_INFO` (algorithms, 17 low-pass entries by ratio), `SCA_YUV_RANGE`, `SCA_UV_SWAP` | yes |
| `SHARPEN_ENABLE/INFO/TUNE_OUT`, `MRNR_ENABLE/INFO` | yes (kdrv programs sharpen; MRNR strengths and smoothing) |
| `TMNR_ENABLE/INFO/MAP_INDEX/MTN_BUF` | yes: reference = the fd's previous source (kept with `video_reserve_buffer`), motion buffer checked against the job's columns |
| `MASK_WIN_INFO/PARAM_INFO/MOSAIC_SIZE` | yes: quadrilaterals to lines (non-convex windows are stored disabled, as the vendor) |
| `PATTERN_IMAGE/SEL` | yes: the selected pattern replaces the source and window |
| `PIPE_MODE`, `MRNR_EDGE_MAP`, `SCA_WK_BUF` | stored and returned only |
| `TMNR_STA_INFO/DATA` | -EINVAL (the vendor has no handler either) |
| `SET_INIT_PARAM`, `SET_UNINIT` | (re)register the entity |
| `GET_HW_SPEC_INFO` | limits and alignments from kdrv's tables |
| `*_REL_FD` | reset the fd's settings of that block |

Errors return -EINVAL (the vendor's -0x16), -EFAULT on bad user memory.

## /proc, parameters, exports

- `/proc/kflow_vpe/ver`, `/proc/kflow_vpe/dump_info` (sizes, job counters,
  palette, fds with settings: enables, masks, pattern, TMNR reference). The vendor's per-block directories (sca,
  sharpen, mrnr, tmnr, mask, palette, flow, vg) with their tuning files
  are not provided.
- Parameters, as the vendor's: `max_vg_job_num` (100), `max_sub_job_grp_num`
  (2), `max_ctl_job_num` (12), `max_chip_num` (1), `max_eng_num` (1),
  `max_minor_num` (1), `sw_bal_mode` (0), `max_total_cam_ch` (0) (shorts),
  `mod_init` (int, 1: register at load). Only the chip/engine/minor counts
  are used. Added: `max_md_lv_num` (NBD's script passes it; ignored) and
  `dbg`.
- Exports, as the vendor's (no module of the boards imports them):
  `vpe_module_init(struct init_info *)` (NULL: the parameters),
  `vpe_module_uninit()`, `vpe_module_get/set(cmd, kernel pointer)`.

## Not implemented

- The vendor's job sorting by `vpe_feat` layer, merging of jobs that share
  a source into one multi-output job, software balancing between logical
  engines (`sw_bal_mode`) and per-engine control jobs: every em chain is
  one kdrv group in arrival order.
- PIP (`src_xy2`/`src_dim2`/`dst_xy2`/`dst_dim2`): read, not used; outputs
  1..3 are never used.
- The vendor's second TMNR reference mode (working buffers the engine
  writes, `SCA_WK_BUF`/refw), `vpe_feat` [31:28] split mode, the pipe
  order.

## Deliberate differences

- Masks on the decoder's reduced copy: the points are divided by its
  ratio (the vendor multiplied only the lines' constant term).

- Jobs that cannot be prepared are completed as failed (the vendor
  returned -1 to em, which loses them).
- Every job chain in kdrv_vpe holds a module reference: rmmod is refused
  (EBUSY) until their callbacks, this module's code, have run.
