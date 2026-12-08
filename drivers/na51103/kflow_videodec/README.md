# open_kflow_videodec (vendor `hdal/kflow_videodec/kflow_videodec.ko`, v1.30)

The HDAL **video decoder flow**: the em entity of type `TYPE_DECODER`
(0x20, `"decode"`) that gs and usr_proc hand playback jobs to. H.264 and
H.265 jobs go to `open_h26xdec` (`kdrv_videodec_h26x_*`), JPEG jobs to the
JPEG decoder of `kdrv_jpg.ko` (`kdrv_videodec_jpeg_*`); the result comes
back as the job's output properties. On the NT98332 NVR this is the path
of all 32 playback channels.

Load order (`Load_NT98332`): after `open_em`, `kdrv_jpg`, `kdrv_jpgdec` and
`open_h26xdec`: `insmod open_kflow_videodec.ko`. It links against
open_h26xdec, open_em and open_log; the kdrv_jpg functions are taken with
`symbol_get()` when first needed, so the module loads (and decodes
H.26x) without kdrv_jpg; JPEG jobs then fail.

The behaviour, worked out from the vendor binary, is described in
[docs/kflow_videodec.md](../docs/kflow_videodec.md); structure names are
those of the NA51068 SDK's GPL `vdodec_main.h` / `kflow_videodec.h`.

## Files

| File | |
|---|---|
| `vdodec_main.c` | module init, entity, putjob / stop, kdrv callbacks, reference buffers, failed-job work, `kflow_videodec_jpeg_get` |
| `vdodec_ioctl.c` | `/dev/vdodec_ioctl` |
| `vdodec_proc.c` | `/proc/videograph/kflow_videodec/*` |
| `vdodec_prop.c` | host-buildable: codec detection, properties to kdrv parameters, results to output properties, hardware spec (tested by `tests/kflow_videodec_test.c`) |

Interfaces: [`include/kflow_videodec/kflow_videodec.h`](../include/kflow_videodec/kflow_videodec.h)
(ioctls), [`include/kdrv_videodec/kdrv_videodec.h`](../include/kdrv_videodec/kdrv_videodec.h)
(h26xdec), [`include/kdrv_videojpeg/kdrv_videodec_jpeg.h`](../include/kdrv_videojpeg/kdrv_videodec_jpeg.h)
(kdrv_jpg's decoder).

## Module parameters

| Name | Default | |
|---|---|---|
| `max_minor_num` | 128 | the entity's minors |
| `max_job_array` | 2048 | entries of the failed-job list |
| `en_h264`, `en_h265`, `en_jpeg` | 1 | 0: jobs of that codec fail |
| `dec_dump_error_bs` | 0 | print the first 32 bytes of a job that fails to start |

## Device `/dev/vdodec_ioctl`

| cmd | arg | |
|---|---|---|
| `0xc0a06466` `KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO` | `KFLOW_VIDEODEC_HW_SPEC_INFO` (0xa0) out | limits and alignments per codec |
| `0x40106482` `VDODEC_IOCTL_SET_H265D_CABAC_BUF` | `VDODEC_BUFFER_INFO` in | the H.265 work buffer to h26xdec |
| `0x40106483` `VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF` | same | |
| `0x40086484` `VDODEC_IOCTL_GET_USER_INFO` | `VDODEC_USER_INFO` in/out | {fd} in, {0, the channel's last property 0x40c} out |
| `0x40106485` / `0x40106486` `VDODEC_IOCTL_SET/RELEASE_JPEG_WK_BUF` | `VDODEC_BUFFER_INFO` in | AArch64 build only at the vendor: the JPEG decoder's 4:2:2 work buffer, to kdrv_jpg (`kdrv_videodec_jpeg_set` 5 / 6); kept, unused (4:2:2 decodes in software here) |
| `0x401c6480` / `0x401c6481` (module param) and others | | accepted, nothing done |

AArch64 (the NBD80N36RA-KL-V3's kflow_videodec.ko 0x01002200 and App):
`VDODEC_BUFFER_INFO` is `{chip_id, long addr_pa, size, ddr_no}`, 24
bytes, so 130 / 131 / 133 / 134 are `0x401864xx`; 102 and 132 are
unchanged (checked in the vendor's `vdodec_ioctl`: copy sizes 0x18 / 8,
fields at 0 / 8 / 16 / 20, and the App's callers). The kdrv blocks follow
the vendor's 64-bit ones: `KDRV_VDODEC_BUFFER_INFO` 32 bytes (addresses
as longs), `KDRV_VDODEC_H26X_PARAM` 0xc0, the CABAC block 40.
AArch32 callers on the AArch64 kernel (`compat_ioctl`): the 16-byte
buffer structure and its `0x401064xx` numbers are converted; the other
commands are laid out alike.

## /proc/videograph/kflow_videodec

`engine_spec`, `dbglevel` (r/w 0..2), `job` (jobs in flight per chip),
`chn` (channels with a kdrv handle), `kdrv_set` (the last parameters per
channel), `cb_data` (the last results), `dump_bs` (r/w: print each H.26x
bitstream's first bytes to the log), `max_ref` (reference frames held per
channel; reading resets the maximum).

## Exports

`kflow_videodec_jpeg_get(fd, 0, KFLOW_VDODEC_JPEG_SHIFT *)`: the shift
offset of a JPEG header from kdrv_jpg (opens the channel if needed). No
module of the stock firmware imports it.

## Differences from the vendor module

- An H.26x job whose output buffer (out buf 0) is smaller than the frame
  of `DST_BG_DIM` fails (the vendor passed a size computed from the
  dimensions, not the buffer's). For H.265 the buffer must also hold
  the MB info after the frame, w*h/16, which every picture writes (the
  NBD80N32RA-KL-V3 App's 4096x2176 buffers are exactly that). H.264
  writes no MB info with h26xdec's `disable_mv_wo` (the vendor's
  default), so the frame alone has to fit; the MB info size passed down
  is the vendor's w*h*5/16 or the room the buffer has after the frame,
  the smaller, the bound h26xdec keeps to with `disable_mv_wo=0`.

- Where the vendor panics (`damnit`) on a channel index past its table, on
  an H.26x result with a sub-copy ratio it has no fraction for (8, 16) or
  with a zero sub size, the job fails instead; in the second case the
  vendor never calls the job back.
- A reference buffer released by h26xdec before the job's callback keeps
  its job item until the callback (the vendor frees the item and then
  cannot find the job).
- `GET_USER_INFO` bounds the channel index (the vendor accepts chip 4 and
  reads past its table).
- Unload closes the kdrv channels still open.
- JPEG: kdrv_jpg is optional at load time (see above).
- The AHB build (v1.31) passes a bitstream that wraps around the end of
  its ring buffer as two pieces (in bufs 0 and 1). Here the second piece
  goes to the decoder in the parameter block's `in_bs_buffer2` (a word
  block the NBD layout leaves unused); open_h26xdec parses a joined copy
  and hands the hardware both pieces in one bitstream descriptor. A job
  whose bitstream does not fit both buffers fails with a message.

## Shared with NA51068

`drivers/na51068/kflow_videodec/` builds `vdodec_main.c`, `vdodec_ioctl.c`
and `vdodec_proc.c` for NT98321/NT98323. Per chip
(`include/kflow_videodec/vdodec_chip.h`): the minors, the failed-job list,
the version, the JPEG job / result types, and whether the property
conversions (`VDODEC_CHIP_OWN_PROP`) and the JPEG backend
(`VDODEC_CHIP_OWN_JPEG`, the `vdodec_jpeg_*` functions of
`vdodec_int.h`) are this tree's or the chip's own.
