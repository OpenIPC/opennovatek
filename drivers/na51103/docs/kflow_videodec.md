# kflow_videodec: the decoder entity

Behaviour of the vendor `hdal/kflow_videodec/kflow_videodec.ko`, worked
out from the NBD build (v1.30, `version=0x01001E00`, Jan 3 2023) and
compared with the AHB build (v1.31, `0x01001F00`, Aug 1 2023). This is
the description `open_kflow_videodec.ko` is written from. Structure names
are those of the NA51068 SDK's GPL `vdodec_main.h` / `kflow_videodec.h`.

## Place in the flow

kflow_videodec is the em entity of type `TYPE_DECODER` (0x20), name
`"decode"`. gs (playback graph) or usr_proc puts decode jobs to it; each
job carries one access unit / one JPEG in `in_buf.buf[0]` and the picture
buffer in `out_buf.buf[0]` (and the reduced "sub" copy in `out_buf.buf[1]`).
It hands H.264/H.265 jobs to `h26xdec.ko` (`kdrv_videodec_h26x_*`) and
JPEG jobs to `kdrv_jpg.ko` (`kdrv_videodec_jpeg_*`), and writes the
result back as the job's output properties before calling the job's
callback.

## Module

Parameters: `max_minor_num` (uint, 128: the entity's minors),
`max_job_array` (uint, 2048: size of the failed-job callback list),
`en_h265`, `en_h264`, `en_jpeg` (int, 1: a job of a disabled codec
fails), `dec_dump_error_bs` (int, 0: on a failed putjob, print the first
32 bytes of the bitstream). Internal: 64 channels per chip, 4 chips.
Exports `kflow_videodec_jpeg_get`.

Init:

1. `kdrv_videodec_h26x_get(0, 4, u8[3])` gives chips / engines /
   channels of the decoder; byte 0 becomes the entity's chip count. If it
   fails, nothing is registered (the module still loads).
2. Entity: chips 4 (replaced by step 1), engines 1, minors = `max_minor_num`, ops = putjob,
   stop. `video_entity_register()`.
3. A single-threaded workqueue `"decoder_cb"` and a delayed work item for
   failed-job callbacks; the failed-job list of `max_job_array` 16-byte
   entries.
4. Per chip (4) a list of jobs in flight with its lock.
5. A job-item pool of `chips(4) * chn(64) * 4` entries and a channel
   table of `4 * 64` entries (index `chip * 64 + minor`).
6. `kdrv_videodec_h26x_set(0, 1, &ops)` with {callback, reserve_buf,
   free_buf}; `kdrv_videodec_jpeg_set(0, 4, &ops)` with {callback}.
7. `/proc/videograph/kflow_videodec/*`, misc device `vdodec_ioctl`.

Exit undoes it in reverse.

## putjob

1. The codec is the low byte of input property `ID_SRC_FMT` (0x001):
   0x91 JPEG, 0x92 H.264, 0x93 H.265 (0x90 and anything else: fail).
2. The codec must be enabled (`en_*`), the job must not be chained
   (`next_job` set: "multi_job"), the fd's engine must be 0, the job
   must have a callback.
3. A free job item is taken (state VG_PUTJOB); it records the job, its
   id, chip, minor and fd.
4. The channel (`chip * 64 + minor`) has a kdrv handle per codec: if none,
   open one (engine 0x3100 H.264, 0x3200 H.265, 0x3300 JPEG, from
   `handle >> 8 & 0xffff`); if the channel's handle is of another codec,
   close it and open the new one. Open failures print the kdrv's channel
   limit (`h26x get 4` / `jpeg get 3`).
5. H.26x: properties to `KDRV_VDODEC_H26X_PARAM` (below), `frame_id` =
   job id, `codec_type`, `fd`; the out buffer's pa is remembered as the
   item's reference key; a copy goes to the channel (for `/proc`);
   `kdrv_videodec_h26x_set(handle, 0, &data)` then
   `kdrv_videodec_h26x_trigger(handle, &data)`. JPEG: properties to the
   JPEG param (`KDRV_VDOJPGD_PARAM` of the shared
   `include/kdrv_videojpeg/kdrv_videodec_jpeg.h`, open_kdrv_jpg's layout),
   `kdrv_videodec_jpeg_trigger(handle, &param, item)`.
6. Success: state TRIGGERED, item on its chip's list. Failure: the item is
   released and the job goes on the failed list; the delayed work sets
   its status to -1 and calls its callback. With the list full the job
   is failed at once, from putjob.

`putjob` returns nothing useful (the vendor's returns garbage in r0; em
ignores it for this entity's jobs, the job's callback carries the result).

### H.26x input properties

| id | |
|---|---|
| 0x700 | bitstream length → `bs_size` (required) |
| 0x501 | `yuv_width_thrd` (required) |
| 0x103 | DST_BG_DIM `w << 16 \| h` → `hdal_rec_bg_dim` (required); w and h must be multiples of 64 |
| 0x511 | `hdal_max_ref_num` (default 3) |
| 0x500 | SUB_YUV ratio: 0 off, 2, 3, 4, 8, 16, 32, 64 accepted, else error |
| 0x516 | byte 1 of the value: `sub_out_pack` = 1 if it is 0 or 1 |
| 0x40c | stored per channel (returned by ioctl 132, the "ts_user_flag") |

Missing one of the three required ids or a misaligned dimension fails
the job. Buffers: `in_bs_buffer` = in buf 0 {ddr_id, pa, va, size};
`out_frame_buffer` = out buf 0 {ddr_id, pa, -, Y+UV size = w*h*3/2 of the
64-aligned dimension}; `mbinfo_buffer` = {out ddr_id, (out pa + Y/UV size +
15) & ~15, -, size w*h*5/16 for H.264, w*h/16 for H.265}; with SUB_YUV
on, `sub_out_frame_buffer` = out buf 1 {ddr_id, pa, -, size}.

### JPEG input properties

0x103 DST_BG_DIM (w must be a multiple of 64, h of 16: only warned; its
product must not be 0) and 0x40c. Param: bitstream ddr_id/pa
(`bs_addr[0]`)/va (`bs_addr_va`), out ddr_id/pa/va/size, job id, and the
size:

- NBD build (0x44-byte block: bitstream 0x08, size 0x10, va 0x28,
  out 0x14/0x18, fd 0x3c, job id 0x40): the first input property's value,
  whatever its id.
- AHB build (0x4c-byte block: bitstream 0x08 / 0x0c, sizes 0x14 / 0x18,
  out 0x1c/0x20, out va 0x28, raw size 0x2c, bitstream va 0x30, fd 0x44,
  job id 0x48): BS_LENGTH (0x700); longer than in buf 0, the rest is a
  second segment in in buf 1 (a wrapped ring buffer).

The block is only passed between kflow_videodec and kdrv_jpg, both open
modules now, so one layout serves both boards: open_kdrv_jpg's, the AHB
one. The open module takes 0x700 when present (else the first property)
and splits over in buf 1 as the AHB build does.

## Completion

### H.26x (`callback(result)`)

The item is found by `result.frame_id` among items in use that are not
CALLBACK_DONE. It must be TRIGGERED. If `result.status == 0` the job's
status is 1 and its output property list is written:

| id | value |
|---|---|
| 0x100 DST_FMT | the four KDRV buffer types of `dst_fmt` mapped to vpd types, one per byte |
| 0x101 DST_XY | 0 |
| 0x103 DST_BG_DIM | `out_bg_dim` as `w << 16 \| h` |
| 0x102 DST_DIM | `out_dim` |
| 0x513 | `sub_bg_dim` (only with `sub_yuv_ratio`) |
| 0x517 | sub ratio fraction (only with `sub_yuv_ratio`): 2 → 0x10002, 3 → 0x10003, 4 → 0x10004, 32 → 0xa0010, 64 → 0xc0010 |
| 0x500 SUB_YUV | 1 with a sub copy, else 0 |
| 0x400 FRAME_INTERLACE | `frame_interlace` |
| 0x001 SRC_FMT | 0x90 |
| 0x007 SRC_TYPE | 0 |
| 0x510 POC_INFO | `poc` |
| 0x512 YUV_RANGE | `yuv_range` |
| 0 | end |

KDRV → vpd buffer type: 4 → 0x10, 5 → 0x11, 6 → 0, 7 → 0x13, 8 → 0x16,
9 → 0x15, 10 → 0x14, others 0. A `sub_yuv_ratio` of 8 or 16, or a zero
`sub_bg_dim` with a ratio set, is a vendor panic (`damnit`) and the job
is never called back; the open module fails the job instead.

Otherwise the job's status is -1. Then the job's callback runs, the item
becomes CALLBACK_DONE and leaves its chip's list, and it is freed unless
the decoder reserved its buffer.

### Reference buffers

`reserve_buf(pa, -, frame_id)`: the item with that pa and job id gets
`video_reserve_buffer(job, 1)` (the output buffer stays allocated after
the job completes); the channel's reference count and its maximum (shown
and reset by `/proc/.../max_ref`) go up. `free_buf(pa, -, frame_id)`:
`video_free_buffer()` on it, count down, item freed.

### JPEG (`callback(result, item)`)

Status 0 → job status 1 and: 0x100 DST_FMT (vpd type of `fmt`), 0x102
DST_DIM, 0x103 DST_BG_DIM, 0x500 0, 0x400 0, 0x007 0, 0x512 2, end.
Otherwise status -1. Callback, CALLBACK_DONE, off the list, item freed.

## stop(fd)

Closes the channel's kdrv handle (JPEG or H.26x by its codec) and clears
it; H.26x also clears the channel's reference maximum. Jobs in flight are
not touched (the kdrv close flushes them through the callback).

## /dev/vdodec_ioctl

| cmd | |
|---|---|
| 0xc0a06466 `KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO` | 0xa0 bytes out (below) |
| 0x40106482 `VDODEC_IOCTL_SET_H265D_CABAC_BUF` | {chip_id, pa, size, ddr_no} in → `h26x_set(chip_id, 2, {buf{ddr, pa, -, size}, chip, ddr})` |
| 0x40106483 `VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF` | same struct → `h26x_set(chip_id, 3, ...)` |
| 0x40086484 user info | {fd, -} in; chip <= 4, engine <= 1, minor <= 128; out {0, channel's 0x40c value} |
| anything else | 0 |

Hardware spec: H.264 and H.265 alike: min 64x64, max 5120x4096, first
align 64x64, extra align 32x2, address alignment 128 / 16 / 128 (first,
extra, mbinfo); format words H.264 {0, 0x10, 0x11, 0x10}, H.265 {0, 0x11,
0x13, 0x10}; bitstream alignment 128; JPEG min 16x16, max 65520x65520,
align 64x16, bitstream / output alignment 4 / 4, format 0x10.

## /proc/videograph/kflow_videodec

`engine_spec` (the spec as text), `dbglevel` (r/w: 0 error, 1 flow, 2
detail), `job` (per chip: `job(id): chn(n) - state`), `chn` (channels
with a kdrv handle), `kdrv_set` (the last parameters given to the kdrv
per channel), `cb_data` (the last callback's results), `dump_bs` (r/w:
print the first bytes of each H.26x bitstream), `max_ref` (reference
counts; reading resets the maximum).

## AHB build (v1.31) differences

Same entity, ioctls and procs. Its H.26x parameter block holds two
bitstream pieces (`bs_size[2]`, two in buffers): a job whose bitstream is
longer than in buf 0 continues in in buf 1 (a wrapped ring buffer). The
open module keeps the NBD parameter block and passes the second piece in
its unused block at 0x38 (`in_bs_buffer2`), for both builds.
