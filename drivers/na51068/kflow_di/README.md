# open_kflow_di (vendor `hdal/kflow_videoprocess/di/kflow_di.ko` 1.1.6)

The HDAL deinterlace flow of NA51068: em entity `kflow_di` (TYPE_DI,
0x42) and `/dev/kflow_di`. It turns em jobs (an interlaced or progressive
capture frame in, a frame of the same size out) into DEI321 job lists for
[open_dei321_drv](../dei321_drv/) and keeps the per-channel GMM / TMNR /
DIE parameters that the HDAL in `Sofia` sets. Details:
[docs/dei321.md](../docs/dei321.md).

    insmod open_kflow_di.ko max_chip_num=1 max_eng_num=1 max_minor_num=32

(`max_minor_num` 16 on AHB80N04R-MH, 32 on AHB80N16T-LM-V2, 1 on
NBD80N32RA-KL; not loaded on AHB88N04R-LM.) Needs open_em, open_log (for
`/proc/videograph`) and open_dei321_drv.

## Files

| File | |
|---|---|
| `kflow_di.c` | module, em entity (putjob, stop), work queue, channels, buffers, references, ioctls, exports, `/proc/videograph/di` |
| `di_logic.h` | host-buildable: properties, the vendor's window checks, IQ defaults, TMNR thresholds, the DEI321 job of a stripe, hardware limits (tested by `tests/kflow_di_test.c`) |
| [`include/kflow_videoprocess/di_ioctl.h`](../include/kflow_videoprocess/di_ioctl.h) | the ioctl ABI: the SDK's GPL header, NA51068's 40-byte `di_hw_info_t` |

What is shared with NA51103: the em glue and the channel/IQ/ioctl code
follow `../../na51103/kflow_dei/kflow_dei.c` (the same vendor code family);
it is a copy adapted to the DEI321 job lists, not a wrapper, because the
engine interface differs throughout.

## /dev/kflow_di

The ioctls of the SDK's `di_ioctl.h`, the numbers the stock App uses
(`Sofia` loads them with movw/movt: the ten GET/SET and 0xc02878db):

| Ioctl | |
|---|---|
| `DI_IOC_GET/SET_GMM_ENABLE` | per channel, default 0 |
| `DI_IOC_GET/SET_GMM_INFO` | `di_gmm_param_t` |
| `DI_IOC_GET/SET_TMNR_ENABLE` | 1 on, 0 follow the job's DIDN mode, else off (default 0) |
| `DI_IOC_GET/SET_TMNR_INFO` | `di_tmnr_param_t` (`auto_k*` stored, unused) |
| `DI_IOC_GET/SET_DIE_INFO` | `di_die_param_t` |
| `DI_IOC_SET_INIT` / `SET_UNINIT` | `di_module_init(info)` / `di_module_uninit()` |
| `DI_IOC_GET_HW_SPEC_INFO` (0xc02878db) | the vendor's answers: 144x48 (160 for a compressed destination) .. 960x960, its alignments |

The channel is the fd's chip/engine/minor; a minor out of range or an
unknown command fails (-EINVAL). Defaults and the limits read back the
same as the vendor module's (`tools/di_ioctl` run on both).

## Exported symbols

`di_module_init(di_die_init_info_t *)` (NULL: the module parameters),
`di_module_uninit()`, `di_module_set(cmd, arg)`, `di_module_get(cmd,
arg)` (kernel pointers), as the vendor's. No module of the boards imports
them.

## em entity

`video_entity_register()` of `kflow_di` with the parameters' chips /
engines / minors. `putjob(root)` checks the chain (TYPE_DI fds in range,
at most 100 jobs outstanding) and returns -1 if it does not hold;
otherwise a work queue builds every job and the chain goes to the engine
as one list (as the vendor's); each job is completed with status 1 or -1
and `root->callback(root)` runs once, after the last. `stop(fd)` releases
the channel's TMNR reference once its jobs are through.

Unlike the vendor's, a job fails whose buffers are bigger than the
engine's 13-bit sizes (8191 x 8191), or whose source buffer does not hold
the frame (`2 * bg_w * bg_h` bytes, both fields) or an enabled channel's
destination buffer a whole picture
(raster and MB as they are, the compressed types as NA51103's
`dei_uti_get_dst_buf_sz`), as NA51103's kflow_dei.

## /proc/videograph/di

`ver`, `dump_info` (parameters, job counters, channels with their
enables, buffers and reference state), `hw_info` (the limits per
destination type), `dbg_level` (the `debug_level` parameter; 3 logs a
line per job). The vendor's many tuning files (`di/*`, `gmm/*`, `tmnr/*`,
`roi/*`, `ts`, `job`, `mm_info`, `ch_fd`, `log_en`, `dbg_msg`) are not
provided: use the ioctls.

## Module parameters

`mod_init` (1), `debug_level` (1), `max_minor_num`, `max_eng_num`,
`max_chip_num` (1 each), `max_h_size` (960), `max_total_cam_ch` (0: every
channel gets state buffers when it needs them), as the vendor's.

## Tested

Host: `tests/kflow_di_test.c` (jobs against the vendor's lists, window
checks, DIDN modes, reference states, thresholds, hardware limits,
defaults, ioctl numbers and sizes). qemu-bench: `tools/di_ioctl` (the same
output as the vendor module), `tests/di_selftest` (progressive,
interleaved, 960H 4:2:0, a chain, three TMNR+GMM frames, bad properties,
a source wider than `max_h_size`, a minor out of range, woven pixels): 83
checks; its lists are the vendor's command for command but for the state
buffers' addresses. Not tried with the stock App (it needs the capture
and graph modules of the other groups).

## Differences from the vendor module

- Processing in an ordered work queue instead of tasklets; state buffers
  are allocated with GFP_KERNEL on first need.
- A job that fails before the engine (bad properties, alignment, wider
  than `max_h_size`) fails and is called back; the vendor's kdrv then ran
  on the freed list and oopsed (seen with its own modules under QEMU).
- The vendor's per-feature /proc tuning files are not provided.
- TMNR references follow the vendor's lists (one reserved buffer per
  channel), checked with em's buffer operations in di_selftest only; the
  vendor's three-slot search for a source that is already reserved
  (capture buffers coming round again) is not reproduced: a new picture
  size or TMNR off releases the buffer.
