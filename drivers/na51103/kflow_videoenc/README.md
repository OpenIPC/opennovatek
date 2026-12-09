# open_kflow_videoenc (vendor `hdal/kflow_videoenc/kflow_videoenc.ko`, v0x01001900)

The HDAL **encode flow**: the em entities for the H.264/H.265 and JPEG
encoders. It takes em's jobs (from the graph service or from usr_proc's
triggers), sets the encoder up from the job's properties and parameter set,
triggers the hardware driver and passes the result back through em.

Load order (`Load_NT98331`): after `open_em`, `open_ms`, `open_kdrv_jpg`,
`open_kdrv_venc` and `open_nvt_vencrc`: `insmod open_kflow_videoenc.ko`.
It needs open_kwrap, open_log, open_em, open_kdrv_venc and open_kdrv_jpg.

The behaviour below was worked out from the vendor module (AHB80N04R-MH-V3,
Aug 2023); the code is this module's own.

## Entities

| em type | name | engine | channels |
|---|---|---|---|
| `TYPE_H26X_ENC` (0x31) | `h26xenc` | open_kdrv_venc | chips × channels from `kdrv_videoenc_get(0, VDOENC_GET_MODULE_INFO)` (default 1 × 32) |
| `TYPE_JPEG_ENC` (0x33) | `mje` | open_kdrv_jpg | 1 × 32 |

One engine-1 entity a type; an fd's chip and minor pick the channel
(`chip × channels + minor`).

## The job flow

1. **putjob** (em's lock held, interrupts off): the job is queued and the
   module's work item kicked. A job that cannot be queued fails at once
   (status -1, callback).
2. **The work item** (process context; the vendor used a tasklet per chip)
   takes the first queued job whose channel has nothing with the hardware
   (one job a channel at a time, as the vendor), opens the kdrv channel if
   needed and sets it up:
   - **H.26x**: input properties `src_fmt` (0x001; 0x10 NV12 or 0x11
     NA51103's compressed 4:2:0, others refused), `src_dim` (0x003),
     `src_frm_rate` (0x008), `fps_ratio` (0x401), `slice_type` (0x809; 2 asks
     for an IDR), `h26x_param_addr` (0x810: the `h26x_param_set`,
     [include/kflow_common/h26x_param.h](../include/kflow_common/h26x_param.h),
     version 0x20200120 required). As the vendor: a new `param_ver` whose
     contents equal the last set applies nothing; otherwise the set's
     `update_mask` says what to apply; a new source format or size applies
     everything. Feature / VUI / deblock (or the first job) →
     `VDOENC_SET_INIT`; rate control → `VDOENC_SET_CBR/VBR/FIXQP/EVBR`; row
     RC, user QP map, AQ, ROI, slice split, GDR → their kdrv settings. Line
     offsets and the chroma offset come from `enc_buf_param`, as the vendor
     takes them; left 0 they are the width and width × height, for an SCE
     source the compressed line (`FORMAT_SIZE_YUV420_SCE`'s: 3 bytes for
     every 4 pixels of the width rounded up to 32, then up to 16; 720 for
     960) and that × height. An SCE source goes to kdrv as `src_cmps_en`
     (the vendor's kflow: `src_fmt == 0x11`), with its line offsets as
     they are: the encoder decompresses it as it reads (FUNC_CFG0 bits 2
     and 3, [../docs/h26x-enc.md](../docs/h26x-enc.md)).
   - **JPEG**: `src_fmt` (4:2:0 only: NA51103 0x10 / 0x11, as its
     kflow_videoenc.ko; NA51068, built with `VENC_JPEG_MB`, only 0x12,
     YUV420 MB, `in_fmt` 420MB, as NA51068's: its engine reads MB scan), `src_dim`, `src_bg_dim` (0x004: the
     buffer, for line offset and chroma), `image_quality` (0x802; else
     `qp_value` 0x853; default 50), `restart_interval` (0x801),
     `flip_rotate` (0x403), and the rate control ones (`bitrate` 0x907,
     `jpeg_vbr_mode` 0x908, `min/max_qp_value` 0x909/0x90a,
     `frame_rate_base/incr` 0x90b/0x90c) → `VDOJPGE_SET_JPEG_PARAM`.
   - **AArch64**: em's property values are 32 bits, so the set's kernel
     address comes as two: `h26x_param_addr` 0x810 the low word and 0x811
     the high one, as the aarch64 kflow_videoenc.ko (0x01001900) combines
     them. Without 0x811 the set is taken as not given (a kernel address
     never has a zero high word there). The set itself is 480 bytes in
     AArch64 (its QP map address is pointer-sized, see `h26x_param.h`).
   Then `video_preprocess()` (its `force_intra`, 0x80c = 1, also asks for
   an IDR) and `kdrv_videoenc_trigger(id, frame)` /
   `kdrv_videoenc_jpeg_trigger(id, item)`.
3. **kdrv's completion** (any context): the job's output properties are
   written, `video_postprocess()` (H.26x: with the bitstream length, 1024
   for a failed picture, as the vendor's `h26xenc_vg_callback`: em's H.26x
   postprocess completes the variable-size output buffer with it; given
   nothing, every picture's buffer completed empty and em logged
   "em_complete_buffer fail!"), the bitstream's cache lines are
   invalidated, the job's status (1 / -1) set and `job->callback(job)`
   called; the channel takes its next job.
   - H.26x output properties, in the vendor's order: `slice_type` 0x809
     (2 I, 4 key P, 0 P), `bitstream_size` 0x700, `vps/sps/pps_offset`
     0x814/0x812/0x813, `bs_offset` 0x815, `svc_layer_type` 0x816, MB counts
     0x833/0x830/0x831/0x832/0x834, CU counts 0x840..0x847, PSNR 0x850..0x852,
     `qp_value` 0x853, `evbr_state` 0x854, `motion_ratio` 0x855.
   - JPEG: `bitstream_size` 0x700 first (downstream relies on it), then
     `bitstream_offset` 0x701 (0: the driver writes the header at the start),
     and, not in the vendor's list, `slice_type` 0x809 = 2 (I): usr_proc's
     synchronous `usr_trigger_video_jpeg_encode()` fails without a slice type.
4. **stop** (`em_stopjob`): queued jobs of the fd fail; the H.26x channel is
   told `VDOENC_SET_STOP` and its next job starts with a new init (IDR).

The kdrv API ([include/kdrv_videoenc](../include/kdrv_videoenc/kdrv_videoenc.h),
[include/kdrv_videojpeg](../include/kdrv_videojpeg/)) is the NA51068
SDK's. Units, as the vendor's kflow fills them: `frame_rate` is frames per
second × 1000, `byte_rate` bytes per second (fixed QP: 0x40000). The
callback is `callback(frame, &frame->result)` for H.26x and
`callback(result, item)` for JPEG, as the vendor's kdrv modules call it.

## /dev/videoenc

Misc device `videoenc`. Commands are matched by number and direction;
structures in [include/kflow_videoenc/kflow_videoenc_h26x.h](../include/kflow_videoenc/kflow_videoenc_h26x.h)
(magic `'e'`).

| nr | command | |
|---|---|---|
| 100 | `KFLOW_VIDEOENC_IOC_FD_OPEN` | open the kdrv channel of `h26x_fd` / `jpeg_fd` (0: none) |
| 101 | `KFLOW_VIDEOENC_IOC_FD_CLOSE` | close them (waits up to 2 s for a running job) |
| 102 | `KFLOW_VIDEOENC_IOC_GET_HW_SPEC_INFO` | the vendor's 0x104-byte answer word for word (sizes, alignments, the input buffer types the H.26x and JPEG engines take, window counts); a caller asking for 0x120 bytes (the AArch64 release's HDAL) gets that release's answer, five more H.26x words and the JPEG block after them; copies the caller's size |
| 104 | `KFLOW_VIDEOENC_IOC_GET_H26X_PARAM` | one block of the parameter set in use |
| 110, 111 | `H26X_ENC_IOC_SET/GET_TMNR_ENABLE`, `..._TMNR_PARAM` | kept a channel, passed to kdrv |
| 120..122 | `..._MASK_WIN`, `..._MASK_PAL`, `..._MASK_MOSAIC_SIZE` | as above |
| 130, 131 | `..._OSG_RGB2YUV`, `..._OSG_WIN` | as above; 8 windows, alpha 0..7 turned into 0..255 (steps 0,1,2,3,4,5,6,8 of 8; above 7 taken as 7, logged) as the vendor; an enabled picture window's (mode 0) picture (`pa_addr`, `line_offset` x `height` bytes, or the picture's own width if wider; width and height 1..8191, the engine's 13 bits) has to lie in the tree's HDAL memory (`/hdal-memory`), else EINVAL: the engine reads it by physical address (a mask window, mode 1, reads none) |
| 140, 141 | `H26X_ENC_IOC_SET/GET_BUFFER_INFO`, `..._RELEASE_BUFFER` | reference buffers for kdrv (`VDOENC_SET_REF_BUF` / `GET_REF_BUF` / `SET_RELEASE_REF_BUF`, kdrv id 0) |
| 150 (12 bytes; 24 in AArch64) | `H26X_ENC_IOC_SET_INFO_BUFFER_INFO` | `{chip_id, addr_pa, size}`: the encoder's info buffer pool (`h26x_enc_set_info_pool`), to kdrv as `VDOENC_SET_INFO_BUF` with id = chip |
| 150, 151 (48 bytes; 72 in AArch64) | `JPEG_ENC_IOC_SET/GET_OSG_WIN` | refused, "jpeg osg not support" (the vendor converts the window, then refuses it) |

In AArch64 the physical addresses in the OSG graphic (`pa_addr`), the
reference buffers and the info buffer are unsigned long, as in the aarch64
vendor module: OSG windows are 72 bytes (131: `0x40486583`), reference
buffers 24 (140, 141: `0x4018658c`), the info buffer 24 (`0x40186596`);
the other structures keep their sizes. The numbers of both widths are
pinned in the header. AArch32 callers on the AArch64 kernel
(`compat_ioctl`) use the AArch32 numbers and layouts: their OSG window,
reference and info buffer structures are converted
(`kflow_videoenc/venc_compat.h`), the parameter set's QP map block on the
way out of GET_H26X_PARAM, and a 0x104-byte HW_SPEC_INFO gets the AArch32
answer; everything else is laid out alike and goes straight through.

Settings given while the channel's hardware is not open are kept and sent
to kdrv after the channel's next `VDOENC_SET_INIT` (TMNR parameters before
its enable, then the OSG colour transform and windows, mask palette,
mosaic and windows).

Others: `-ENOTTY` ("Unknow venc command"). A setting kdrv refuses is
kept (GET returns it), logged once a channel, and the ioctl returns -EIO.

Without HDAL nothing opens the channels; this module opens a channel when
its first job arrives (the vendor failed such a job).

## /proc/videograph/kflow_videoenc

| File | |
|---|---|
| `engine_spec` | size ranges, alignments, windows, channel counts |
| `draw_win` | OSG windows of the open H.26x channels |
| `h26x_dbglevel`, `jpeg_dbglevel` | log level (printm): 0 none, 1 flow, 2 detail; write a number |
| `h26x_job`, `jpeg_job` | jobs queued / with the hardware and their state (`vg_putjob`, `prepare_trigger`, `triggered`, `callback_done`), per-channel counts |
| `h26x_param`, `jpeg_param` | each open channel's setup |

Formats are this module's own, close to the vendor's. `Load_NT98331` writes
`/proc/videograph/kflow_videoenc/qp_ratio`, which the vendor module does
not have either: the write fails, as with the vendor.

## Module parameters

`kflow_venc_dbg_bs` (int): non-zero logs (printm) the first and last bytes
of every bitstream.

## Exports

None (as the vendor).

## Deliberate differences from the vendor module

- Jobs are set up in a work item, not a tasklet: setting a channel up may
  allocate (kdrv's working memory) and sleep.
- A channel is opened when its first job arrives, without
  `KFLOW_VIDEOENC_IOC_FD_OPEN`.
- Error paths log and fail the job; the vendor called `damnit()` for some
  ("Exceed max chn_data array", "First property is not bs_size").
- A failed picture reports `bitstream_size` 0 (the vendor wrote 1024).
- The rate control block's NA51103 words are passed in fields appended to
  the NA51068 kdrv structures: CBR and VBR key P period, key P / SVC layer
  2, 3 / long-term weights, motion AQ and largest frame (parameter set bytes
  124..148, VBR after `change_pos` at 124), EVBR SVC / long-term weights and
  largest frame (156..168: the 16 bytes `h26x_param.h` calls unknown).
  The NA51103 KDRV_VDOENC_PARAM's second bitstream buffer is not passed.
- `KDRV_VDOENC_INIT.multi_layer` (H.265 temporal sub-layers) is left 0:
  the parameter set has no field for it (`svc_layer` sets SVC), as with
  the vendor's multi_layer 0.
- Module unload waits (up to 3 s) for jobs with the hardware before
  closing the channels.

## Tests

- `tests/kflow_videoenc_test.c` (host): parameter set layout against the
  offsets the vendor reads, properties, the `param_ver`/`update_mask`
  logic, init / rate control / row RC / AQ / ROI mapping, frames, result
  properties, JPEG.
- `tests/venc_e2e/venc_e2e.ko` (qemu): the whole path through usr_proc's
  trigger API, em, this module and the kdrv drivers (H.264, H.265, JPEG).
- `tools/videoenc test` (qemu): `/dev/videoenc` as HDAL uses it -- channel
  open/close, limits, OSG windows and colour transform, mask windows,
  palette and mosaic set and read back, the refused JPEG OSG and unknown
  commands.
