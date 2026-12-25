# open_kflow_dei (vendor `kflow_videoprocess/dei/kflow_dei.ko` 2.0.5)

The HDAL deinterlace flow: em entity `kflow_dei` (type `TYPE_DI`, 0x42)
and `/dev/kflow_dei`. It turns em jobs (capture fields in, a frame out)
into engine jobs for [`open_kdrv_dei`](../kdrv_dei/), and keeps the
per-channel GMM / TMNR / DIE parameters that the HDAL sets. Details:
[docs/dei.md](../docs/dei.md). AHB80N04R-MH-V3 (DVR) only.

    insmod open_kflow_dei.ko max_chip_num=1 max_eng_num=1 max_minor_num=255 max_total_cam_ch=2

Needs open_em (and open_kdrv_dei) loaded first.

## Device node: /dev/kflow_dei

Ioctls (numbers and structures in
[`include/kflow_videoprocess/di_ioctl.h`](../include/kflow_videoprocess/di_ioctl.h),
ported from the NA51068 SDK's GPL `di_ioctl.h` and checked against this
module's handlers):

| Ioctl | |
|---|---|
| `DI_IOC_GET/SET_GMM_ENABLE` | per channel; 0 off, else on (default 0) |
| `DI_IOC_GET/SET_GMM_INFO` | `di_gmm_param_t` (stored, applied per job) |
| `DI_IOC_GET/SET_TMNR_ENABLE` | 1 on, 0 follow the job's `ID_DIDN_MODE`, else off (default 0) |
| `DI_IOC_GET/SET_TMNR_INFO` | `di_tmnr_param_t`; `auto_k*` stored, unused (as the vendor) |
| `DI_IOC_GET/SET_DIE_INFO` | `di_die_param_t` |
| `DI_IOC_SET_INIT` / `SET_UNINIT` | `dei_module_init(info)` / `dei_module_uninit()` |
| `DI_IOC_GET_HW_SPEC_INFO` | limits and alignments for a source/destination format |

The channel is the fd's chip/engine/minor (the type byte is ignored, as
the vendor does); values are not range-checked (neither are they by the
vendor). An fd out of range fails with -EINVAL.

## Exported symbols

`dei_module_init(di_die_init_info_t *)` (NULL: module parameters),
`dei_module_uninit()`, `dei_module_set(cmd, arg)`, `dei_module_get(cmd,
arg)` -- the ioctls with kernel pointers; set/get return -1 for an
unknown command and 0 otherwise, as the vendor. Nothing on the boards
imports them.

## em entity

`video_entity_register()` of `kflow_dei`, `chips/engines/minors` from the
parameters. `putjob(root)` checks the chain (fd type 0x42, chip/engine/
minor in range, at most `max_vg_job_num` jobs outstanding) and returns -1
if it does not hold; otherwise every job of the chain is processed by an
ordered work queue and completed with `status` 1 or -1, and
`root->callback(root)` runs once, after the last one (from kdrv_dei's IRQ
thread). Properties read: `ID_SRC_FMT`, `ID_SRC_XY`, `ID_SRC_DIM`,
`ID_SRC_BG_DIM`, `ID_DST_FMT`, `ID_DST_XY`, `ID_DST_DIM`,
`ID_DST_BG_DIM`, `ID_FRAME_INTERLACE`, `ID_DIDN_MODE` (0x703); none are
written. `stop(fd)` drops the channel's TMNR references once its jobs are
through (the vendor's `dei_tmnr_flush_ref_buffer`).

Per channel, on first need, up to `max_total_cam_ch` channels get their
engine state buffers (TMNR variance 4 KiB, motion 512 B, PMMB 1088 B, GMM
65280 B, per 960-pixel stripe of `max_h_size`); a channel without them
still deinterlaces, without TMNR, GMM and PMMB.

## /proc/kflow_dei

`info` (parameters, job counters, channels with their enables, buffers,
references) and `version`. The vendor's many per-feature debug files
(`dif/*`, `gmm/*`, `tmnr/*`, `roi/*`, `flow/*`, `vg/*`) are not provided:
use the ioctls ([`tools/dei_ioctl`](../tools/dei_ioctl.c)).

## Module parameters

Same names and defaults as the vendor: `mod_init` 1, `max_h_size` 960,
`max_total_cam_ch` 0, `max_minor_num` 1, `max_eng_num` 1, `max_chip_num`
1, `max_ctl_job_num` 12 (accepted, not used), `max_vg_job_num` 100.
`max_chip_num`/`max_eng_num` are lowered to what kdrv_dei reports.

## Differences from the vendor module

- Job processing runs in a work queue (the vendor: tasklets), so state
  buffers are allocated with `GFP_KERNEL` on first use.
- TMNR references: the two previous source frames of the channel (the
  vendor keeps three slots with a pre-reserve step); only jobs that came
  through `em_putjob` reserve them.
- A job whose stripes the engine refuses fails (status -1) and still
  calls back; the vendor does the same. A source wider than 4 stripes
  (3840) fails instead of writing past the state buffers.
- Stripes beyond the channel's buffers (a job wider than `max_h_size`)
  run without TMNR/GMM/PMMB instead of using buffers past the end.
- No `/proc` IQ files; `dif_en` (only settable there) stays 1.
- Window alignments are checked once, by kdrv_dei (the vendor checks in
  kflow_dei and again in kdrv_dei); a refused job fails either way. A
  height that is not a multiple of 16 (a 1080-line 1080i frame) is
  refused, as by the vendor; vcap316 has no 1080i norm, its interlaced
  norms give 576/480-line frames (docs/dei.md).

Source heights (`ID_SRC_DIM`, `ID_SRC_BG_DIM`) are the frame's, both
fields, as the destination's. They go to the engine unchanged, as the
vendor's, and the engine reads half of them from each field. A source
buffer is one 4:2:2 frame (`bg_w * bg_h * 2` bytes) for either source
type. A job whose source and destination windows differ in height fails
(the engine does not scale; the vendor would leave rows unwritten), and
the TMNR references are dropped when the window, the source type or the
buffer size changes.

Tested: host (`tests/kflow_dei_test.c`: ioctl numbers and sizes,
properties, DIDN modes, stripes, defaults, thresholds, configurations,
hw info), in qemu-bench (`tools/dei_ioctl` round trips;
`tests/dei_selftest`: D1, two-stripe, chained, bad, refused jobs,
references reserved/freed through em buffer operations). On the NT98332
(the same engine): em jobs of a 720x576 frame, interleaved and as two
fields one after the other, deinterlaced whole. Not tested against the
stock App (its pipeline needs vcap and gs, not replaced yet).
