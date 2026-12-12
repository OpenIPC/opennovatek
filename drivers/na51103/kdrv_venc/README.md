# open_kdrv_venc

Open replacement for `hdal/kdrv_videoenc/kdrv_venc.ko`, the driver of
NA51103's H.264 / H.265 encoder (`venc@f0500000`, `"nvt,venc"`, irq 7).
kflow_videoenc codes pictures through it (the `kdrv_videoenc_*` API) and
nvt_vencrc plugs its rate control into it (`rc_cb_init`). The register
interface is in [docs/h26x-enc.md](../docs/h26x-enc.md).

## What it does

- Channels: `kdrv_videoenc_open(chip, engine)` gives a channel id
  (0 .. `max_total_cam_ch` - 1), `kdrv_videoenc_close(id)`.
- `VDOENC_SET_INIT` sets a channel up: H.264 (Baseline/Main/High, CAVLC
  or CABAC) or H.265 (Main), any size up to `h26x_enc_max_width/height`
  (width a multiple of 8, coded rounded up to 16 and cropped), GOP,
  QP ranges, chroma QP offsets, deblocking (HDAL's disable_db / alpha /
  beta), SAO (H.265), VUI (SAR, video format, range, colour description,
  timing). With `buf_addr` 0 the driver allocates the channel's working
  memory (DMA-coherent); else `buf_addr` is the vendor's kernel virtual
  address of a buffer of at least `VDOENC_GET_MEM_SIZE` bytes (translated
  with `vos_cpu_get_phy_addr`; an address that does not translate is
  taken as physical, with a warning).
- `kdrv_videoenc_trigger(id, KDRV_VDOENC_FRAME *)` queues a picture (NV12
  source by physical address and line offsets, bitstream buffer by
  physical address and size) and returns; an ordered workqueue codes the
  pictures one at a time and calls the channel's callback with
  `(frame, &frame->result)`, no driver lock held. The result: status,
  slice type, `bs_len` (bytes from the buffer start, headers included),
  `vps/sps/pps_offset` on an IDR (-1 otherwise), `bs_offset` (the slice
  NAL), `frame_qp`, block counts, `motion_ratio`, `evbr_still_state`;
  `param.base_qp`, `frm_type`, `nxt_frm_type` are filled as well.
- Pictures: IDR then P, an IDR every `gop` pictures and after
  `VDOENC_SET_RESET_IFRAME` (and after a failed picture). The driver
  writes the parameter sets and slice headers (ported from the NS02501
  SDK, see below) and hands them to the engine in the BSDMA list.
- Temporal layers (`e_svc` 1: two, 2: three) and a long-term reference
  (`ltr_interval`, `ltr_pre_ref`: key P pictures refer to the long-term
  picture, which they refresh with pre-ref), both codecs: up to three
  frame buffers (separate reconstruction and reference, each with its
  side info / co-located MVs), H.264 nal_ref_idc, reference list
  modification and long-term marking, H.265 RPS selection, long-term POC,
  temporal ids (`multi_layer`), the long-term bits of DSF_CFG; results
  give key P slice types and `svc_layer`; rate control is told
  `uiLTRFrame` and `uiSVCLayer`. The vendor's set-up checks apply (SVC
  over 2 off, an interval not below the GOP off).
- Engine: link-list mode (`h26x_enc_link_list=1`, the vendor default, one
  job a list) or direct register loading (`=0`); a picture not done in
  1 s, a full bitstream buffer or an engine error fails the picture
  (callback with `KDRV_VDOENC_FAIL`), resets the engine and forces an IDR.
- Rate control: `rc_cb_init()` returns the hook table nvt_vencrc fills;
  `rc_cb_release()` clears it; `rc_cb_get_state(chn)` gives a channel's
  `H26XEncRC`. The hooks are called under a spinlock: Init at set-up, on
  `VDOENC_SET_CBR/VBR/EVBR/FIXQP` and before the first Prepare when the
  table appeared later; Prepare per picture (its QP, clamped to the
  picture type's range), Update after it (bytes, average QP, motion
  ratio). Without the table the channel codes with the initial I/P QPs
  (or FIXQP's). SET_INIT starts CBR at `byte_rate` (fixed QP if 0).
- Rate control parameters: CBR / VBR / EVBR / FIXQP map to
  `H26XEncRCParam`, with NA51103's extra words (key P period, KP / P2 /
  P3 / LT weights, motion AQ strength, max frame size).
- OSG and masks (`VDOENC_SET/GET_OSG_WIN`, `OSG_RGB`, `MASK_WIN`,
  `MASK_PAL`, `MASK_MOSAIC`): 8 OSD windows (graphic by physical
  address, types 0 and 2..6, alpha, colour key, QP delta), the RGB-to-YUV
  matrix, 8 quadrilateral masks (palette or mosaic, alpha, line hit),
  the mask palette and mosaic size, the vendor's defaults until set,
  kept across set-ups. `OSG_PAL` is accepted and ignored, as by the
  vendor.
- AQ, on by default with the vendor's parameters; `VDOENC_SET/GET_AQ`.
- Row-level rate control (`VDOENC_SET/GET_ROWRC`): off until set, as the
  vendor; a SET starts from the vendor's parameter defaults. It needs a
  target from nvt_vencrc (off without it, as in the vendor).
- GDR (`VDOENC_SET/GET_GDR`): intra refresh bands as the vendor sweeps
  them.
- ROI (`VDOENC_SET/GET_ROI`, 10 windows, delta or fixed QP), user QP map
  (`SET/GET_QPMAP`, physical address), slice split
  (`SET/GET_SLICESPLIT`, up to 120 slices).
- Rotation (`rotate` 1 counter-clockwise, 2 clockwise; 3 as the vendor,
  untransposed): the source coded transposed (FUNC_CFG0 [10:9]); the
  registers and headers are checked on the host, and with x264 / x265 in
  the qemu build the rotated pictures decode to the turned source
  (target, `venc_psnr.py`).
- Compressed (SCE) sources (`param.src_cmps_en`, kflow_videoenc's YUV420
  SCE, HDAL's line offsets of 3/4 of the width): FUNC_CFG0 bits 2 and 3,
  the line offsets as given, as the vendor
  ([docs/h26x-enc.md](../docs/h26x-enc.md), "Compressed (SCE) source");
  the trigger holds the luma line offset against a compressed line
  instead of the width. Checked on the host and, in qemu-bench (which
  reads an SCE source as the plain picture, like its capture writes
  one), by venc_selftest / venc_e2e pictures that decode to the source.
- TMNR, the engine's noise reduction of the source (`VDOENC_SET/GET_TMNR_EN`,
  `SET/GET_TMNR_PARAM`, `GET_TMNR_MEM_SIZE`): the vendor's parameter
  block and defaults, reference compression tables and dithering,
  programmed from the first TMNR call on; its buffers are driver memory
  while it is on. Written from the vendor binary; the qemu model does not
  filter, so only the register packing (host test) and that pictures
  complete with it on (target test) are checked, not the filtering.
- `VDOENC_SET_INFO_BUF` (id = chip): accepted and shown in `info`, not
  used (channels have their own control memory).
- `VDOENC_SET_REF_BUF`, `SET_RELEASE_REF_BUF`, `GET_REF_BUF` (id = chip):
  the vendor's per-chip reference pool, which libhdal's
  `hd_common_mem_init()` fills through `/dev/videoenc` before any channel
  exists, one buffer per channel the App will open, sized for it.
  Recorded by `chip_id` (up to 4) and `buf_id` (0..255, as the vendor's
  `h26xenc_insert_buffer_to_mem_pool`; the AHB80N16T-LM-V2's libhdal of
  Nov 2021 numbers its 16th buffer 64). As the vendor's
  channels take their frame buffers from this pool
  (`allocate_buffer_from_mem_pool`), a channel's SET_INIT without its own
  `buf_addr` takes, for each frame buffer, the smallest free buffer of
  chip 0 of at least the vendor's size for a reference
  (`h264/h265Enc_queryPaMemSize`, docs/h26x-enc.md "Memory") and gives
  them back at close; its other buffers (H.265 aux, row RC: tens of KB)
  are driver memory. Only when the pool has too few such buffers does it
  allocate all of it (coherent DMA memory, which the NVR's kernels have
  little of: without the pool, half of an 8-stream App's channels failed
  with "out of DMA memory"; sized for the whole channel, 15 of Sofia's 16
  main streams failed so, until the blocks went by the vendor's sizes). A channel's TMNR buffer comes from
  the pool the same way (cleared through a mapping), its own DMA memory
  only when no free buffer fits; it is sized as the vendor's
  `h26xEnc_queryTmnrPaBufSize` for the configured reference compression
  (on by default), which is what libhdal's pool holds (1080p: 2366464
  bytes in a 2949120 slot; uncompressed, 3149824, it took a main stream's
  4055040 frame-buffer slot and three of the AHB80N04R-MH-V3 App's four
  main streams found none). The vendor takes the first free buffer (list
  order) when a channel's first job starts; ours are taken at SET_INIT /
  TMNR set-up, in another order, where a first fit put Sofia's sub
  streams into its main streams' slots: the smallest that fits lands each
  where libhdal meant it. When none is free, as the vendor's allocator
  (its second pass, `h26xenc_force_release_buffer`), an idle channel
  holding one that fits, which it took for less, gives its buffers
  back and takes others before its next picture (an IDR); the one
  wasting most goes first, one needing as much is left alone (two mains
  would take turns). The AHB80N04R-MH-V3 App first sets all eight
  channels up as 704x480 H.264, which spreads them over the main
  streams' slots; when the mains are set up again as 1080p H.265 the
  subs still hold those, and without this two mains never coded past
  their third picture (their set-up failed with every job).
  `VDOENC_SET_STOP` gives a channel's pool buffers back too
  (`h26xenc_stop` → `h26xenc_release_all_reference_buffer`). It comes
  from em's stop, under em's ops spinlock with interrupts off, so it only
  marks the channel and returns: a work item on the engine's queue (or
  the worker, before the channel's next picture, if that comes first)
  does the stop under the channel's lock, which the worker holds for a
  whole picture. The worker also does other channels' pending stops
  between pictures (the work item waits behind it), a reference buffer
  set or release (ioctl) does them first, a set-up (`VDOENC_SET_INIT`)
  does its channel's first, and a close or open drops one. `info`
  lists the buffers, which channel uses each and what for. A buffer in
  use stays as it is until its channel gives it back:
  releasing or replacing it is refused (-1, so EIO), and the release of
  the whole pool keeps such buffers (and fails), so no second channel
  can be given the same memory.
- `VDOENC_GET_MEM_SIZE`, `GET_DESC` (the parameter sets), `GET_ISIFRAME`,
  `GET_GOPNUM`, `GET_RC/CBR/VBR/EVBR/FIXQP`, `GET_SPEC_INFO`,
  `GET_MODULE_INFO`.

SET_INIT follows the vendor's checks: 208x144 at least, GOP <= 4096 (else
30), H.264 `disable_db` 0/1 (2 and more become 0), offsets -12..12.

Not implemented (set returns -1, logged): smart ROI, MD, 3DNR (SET_3DNR / 3DNRCB),
H.265 tiles, direct (D2D) or output sources, reference (FBC) compression
(coded without, with a warning), several jobs a link list
(`h26xenc_max_ll_num` is accepted, one job a list is used). The vendor's
other tuning blocks that default off (LPM, RND, JND, BGR, motion AQ
beyond its defaults) are not programmed.

The source CbCr order bit (FUNC_CFG0 bit 17) follows the vendor's
`SourceCbCrIv` default (1) and `param.src_cbcr_iv` is ignored, as the
vendor does; the mask palette's chroma is swapped accordingly.

## Module parameters

The vendor's, with its defaults: `h26x_enc_max_width` (1920),
`h26x_enc_max_height` (1088), `max_total_cam_ch` (8, the channel count),
`h26x_enc_max_chn` (12), `h26x_enc_max_chip` (1), `h26x_enc_link_list`
(1), `h26xenc_max_ll_num` (2, not used), `h26x_enc_set_info_pool` (1, not
used: no info pool), `h26x_enc_auto_sleep_sram` (1, not used),
`h26x_enc_auto_gating_clock` (1: the clock is enabled for coding),
`h26xe_clk` (0; MHz, or Hz when above 100000 as the boards' load scripts give it, `380000000`; set on the `f0500000.venc` clock when given).

## /proc/kdrv_venc

The vendor's names. `info` (channels, rate control), `chn_info`
(per-channel set-up and state), `engine` (base, irq, done/failed/time-outs,
last interrupt), `job` (the queue), `utilization` (busy share since the
last read), `buf` (memory layout), `ref`, `ll`; `dbglevel` and
`gating_en` read and write. `mem_pool`, `show_param`, `enc_param`, `tmnr`,
`dbg` and `param/*` (rdo264, rdo265, fro264, fro265, var, lpm264, lpm265,
rowrc, aq, rnd, scd, motion_aq, qp265, jnd, bgr, gdr, osg_rgb,
mask_param) exist and say they are not implemented (writes:
-EOPNOTSUPP); the tuning values the vendor sets through them by default
are programmed as constants.

## Exports

`kdrv_videoenc_open`, `kdrv_videoenc_close`, `kdrv_videoenc_set`,
`kdrv_videoenc_get`, `kdrv_videoenc_trigger`, `rc_cb_init` (as the vendor),
`rc_cb_release`, `rc_cb_get_state` (include/nvt_vencrc/h26xenc_rc.h).

## Sources and differences

- `venc_bs.c` (bit writer) and `venc_hdr.c` (SPS/PPS/VPS/VUI/slice
  headers) are ported from the Novatek NS02501 (NT98533) HDAL SDK, GPL:
  `kdrv_builtin/nvt_vdocdc/h26x/src/h26x_bitstream.c`,
  `h26x/src/h26x_common.c`, `h264/src/h264enc_header.c`,
  `h265/src/h265enc_header.c`, reduced to one slice and IDR/P pictures;
  NA51103 deviations (HEVC colour description always present,
  cu_qp_delta on, weighted prediction off) follow the vendor binary.
- The picture order with temporal layers and the long-term reference
  (`venc_codec.c`: `h264_order`, `h265_layers`, `h265_order`, the
  `venc_done` updates) is ported from the same SDK's
  `h264/src/h264enc_int.c` (h264Enc_modifyRefFrm, updatePicCfg),
  `h264/src/h264enc_api.c` (nal_ref_idc, getSVCLabel),
  `h265/src/h265enc_int.c` (init_tid, the RPS set-up, preparePicCfg,
  modifyRefFrm) and `h265/src/h265enc_api.c` (updateLtPOC), with
  NA51103's differences (docs/h26x-enc.md).
- Everything else (register image, link list, report, sequence and
  picture register values, the tuning defaults) is written from the
  description in docs/h26x-enc.md, worked out from the vendor binary.
- Not copied: H.264 with `ltr_pre_ref` and an interval <= 1 << svc
  (the vendor's key P slices then name a long-term picture it never
  marked; here those refer to the IDR, pre-ref off, logged).
- H.265 `general_tier_flag`: the vendor's profile_tier_level writes 1
  (High tier); this driver writes 0 (Main), as the NT98533 source.
- Not copied: the vendor clears the rate control table without a lock
  (`rc_cb_release` takes the lock the hooks run under); the NT98533 source
  writes the H.265 slice header without emulation prevention (here it is
  applied).

## Testing

`tests/kdrv_venc_test.c` (host): the bit writer and emulation prevention,
H.264 and H.265 parameter sets and slice headers parsed back field by
field, GOP order, the register image of a reference configuration, the
BSDMA list, the link list, the report; for SVC / long-term set-ups (both
codecs, svc 0..2, intervals 3..5, with and without pre-ref) a model of the
decoder's reference handling (H.264 sliding window, MMCO, list
modification; H.265 RPS) run over the written slice headers checks that
each P picture's RefPicList0[0] is the frame buffer the engine reads and
that the DPB fits the SPS (`VENC_DUMP=<dir>` writes the streams, headers
and a filler, for `ffmpeg -bsf:v trace_headers`). `tests/venc_selftest/` (target):
encodes 320x240 H.264 and H.265 pictures through the kdrv API (one channel
with driver memory, one with a caller buffer) and checks every result,
then a channel a codec with SVC and a long-term interval (slice types,
key P, `svc_layer`), one with TMNR (defaults and parameters read back,
pictures coded with it on), rotated ones (H.265 in a caller buffer of
`VDOENC_GET_MEM_SIZE` bytes) and ones with an SCE source (line offsets
of 3/4 of the width; the same offsets without SCE refused);
it passes in qemu-bench's `nt98331` machine in link-list and direct mode,
with and without open_nvt_vencrc. With x264 / x265 in the qemu build the
model codes real slices under the driver's headers; `venc_selftest` and
`venc_e2e` log their pictures (`dump_bs=1`, `../tests/venc_bs_dump.h`),
and `tests/venc_psnr.py LOG` decodes them with ffmpeg and checks them
against their source (luma 41..52 dB), SVC / long-term pictures (a
moving source: the reference each names is the one the model codes
against) and H.265 slice split (a CTB row a slice) included. Without x264 / x265
the slice is a filler NAL (the check reports it and skips); the report
statistics are the model's; nothing has run on hardware.
