# open_kdrv_jpg (vendor `hdal/kdrv_videojpeg/kdrv_jpg.ko`)

Driver for the JPEG codec engine (`jpeg@f0320000`, `"nvt,kdrv_jpg"`, IRQ
17): JPEG encoding for `kflow_videoenc` (snapshots, MJPEG) and the decode
channel API for `kflow_videodec`. Registers, sequences, the header and the
vendor's interfaces: [docs/jpeg.md](../docs/jpeg.md). API:
[`include/kdrv_videojpeg/`](../include/kdrv_videojpeg/).

Load after `open_kwrap.ko` (cache maintenance); `Load_NT98331` loads it as

    insmod open_kdrv_jpg.ko jpeg_enc_max_chn=18 jpeg_dec_max_chn=8

followed by `kdrv_jpgdec.ko` (the software decoder, which registers itself).

## What it does

- Encoder channels (`kdrv_videoenc_jpeg_open(0, engine)` -> `0x004200nn`
  ids). A frame is NV12 4:2:0 (or 4:2:2) at physical Y / CbCr addresses
  with line offsets; the driver writes the JPEG header (SOI, APP0 JFIF,
  DQT, SOF0, DHT, DRI, SOS) into the bitstream buffer, loads the Q and
  Huffman tables, and starts the engine right behind the header; the
  engine writes the scan and EOI. The buffer then holds one complete JPEG
  of `bs_len` bytes starting at its first byte.
- Quality 1..100 (IJG scaling of the Annex K tables), restart interval,
  rotation (90 counter-clockwise, 90 clockwise, 180), the vendor's `jpeg_enc_uv_swap` (default 1:
  the engine reads the chroma plane swapped), format transform.
- Rate control per channel (`VDOJPGE_SET_JPEG_RC`): CBR and VBR as the
  vendor's "BRC2" scheme (quality steps of 2 against a +-5 % frame target,
  VBR falls back to CBR when the last second's bytes exceed the bit rate).
- Jobs queue (256 deep) and run one at a time; completion runs on an
  ordered high-priority workqueue: the callback is called there, with no
  lock held. Every job ends: frame end, buffer full, or the timeout (2 s,
  `/proc/kdrv_jpeg/timeout`), after which the engine is aborted and reset.
- A decode bitstream that wraps the ring buffer (`bs_addr[1]` /
  `bs_size[1]`, which open_kflow_videodec fills on AHB): segment 1 has no
  virtual address of its own, so it is taken in segment 0's mapping at its
  physical distance (checked with `vos_cpu_get_phy_addr`, refused if it is
  not there); the header is parsed from a joined 16 KiB prefix and the
  software decoder gets the two segments joined in one buffer
  (`jpg_seg1_va`, `jpg_bs_join` in jpg_logic.h, host-tested with every
  split point through the header and scan).
- Decoder channels (`0x003300nn` ids): the JPEG header is parsed (and
  `width`, `height`, `yuv_fmt`, `c_addr` filled in) and the output buffer
  checked (`ALIGN64(w) * ALIGN16(h) * 3 / 2` bytes, as the vendor). Baseline
  4:2:0 pictures whose Cb and Cr share their tables, in one segment with
  the scan word aligned, are decoded by the engine, programmed as the
  vendor's `jpeg_dec_trigger` does (docs/jpeg.md, "Decode"; the tables
  the components name, the decode-error interrupt enabled). Everything
  else -- and any picture the engine fails on (error interrupt, timeout,
  refused programming) -- goes to the software decoder registered with
  `jpeg_register_func()` (`kdrv_jpgdec.ko`) on the workqueue. The callback
  gets a `KDRV_VDOJPGD_RESULT` either way. The engine writes CbCr swapped
  when `jpeg_dec_uv_swap` is 1 (default), as the vendor programs it; the
  software decoder's order is its own (`honor_uv_swap`).
  `jpeg_hw_decode=0` (not a vendor parameter) decodes everything in
  software; `/proc/kdrv_jpeg/job` counts the pictures of each path.

## Exported symbols

All 18 of the vendor module:

| Symbol | |
|---|---|
| `kdrv_videoenc_jpeg_open(chip, engine)` | encode channel id, or -1 |
| `kdrv_videoenc_jpeg_close(id)` | 0 / -1 |
| `kdrv_videoenc_jpeg_set(id, parm, p)` | 0 freq, 1 info (accepted), 2 rate control `KDRV_VDOJPGE_RC`, 3 callback (`KDRV_CALLBACK_FUNC *`, all channels), 4 frame `KDRV_VDOJPGE_PARAM`; 5..7 OSG: -1 |
| `kdrv_videoenc_jpeg_get(id, parm, p)` | 0 rate control, 4 frequency, 5 chip info, 6 counters `{put, done, fail, timeout}`; 1..3 OSG: -1 |
| `kdrv_videoenc_jpeg_trigger(id, user_data)` | encode the channel's frame; 0 when queued, the callback gets `(KDRV_VDOJPGE_RESULT *, user_data)`; without a callback it waits (process context) |
| `kdrv_videodec_jpeg_open/close/set/get` | decode channels; set 4 callback, 5 / 6 the 4:2:2 work buffer (`KDRV_VDOJPGD_WORKBUF`, the AArch64 vendor build's; recorded, shown in `/proc`, not used); get 1 shift offset (`KDRV_VDOJPGD_SHIFT`), 3 chip info |
| `kdrv_videodec_jpeg_trigger(id, KDRV_VDOJPGD_PARAM *, user_data)` | decode on the engine or in software, see above; -1 for a picture neither can take |
| `jpeg_register_func(JPEG_SW_DEC_FUNC *)`, `jpeg_deregister_func()` | the software decoder (deregister waits for a decode in progress) |
| `jpeg_open/close(chip, engine, io_addr)` | 0 for this engine's register base, else -5 |
| `jpeg_get_bssize(io_addr)` | bytes coded so far / of the last frame |
| `jpeg_get_brcinfo(rho[7], io_addr)` | the rho counters |
| `jpeg_set_config(id, v)`, `jpeg_get_config(id)` | 0 check DMA idle before reset, 1 frequency (MHz, recorded), 2 (open only) register base (AArch32 only; 0 in AArch64) |

`io_addr` and the kernel virtual addresses in `KDRV_VDOJPGE_PARAM`,
`KDRV_VDOJPGD_PARAM` and `KDRV_VDOJPGD_SHIFT` are longs (pointer-sized in
AArch64, as the vendor's 64-bit build has them); physical addresses stay
32 bits.

`KDRV_VDOJPGE_RESULT` is `{status (0 / 0xFFFF), job_id, bs_len, 0,
bs_offset (always 0)}`.

## Module parameters

The vendor's names and defaults: `jpeg_debug_level` (2),
`jpeg_enc_max_chn` (48), `jpeg_dec_max_chn` (16), `jpeg_enc_uv_swap` (1),
`jpeg_dec_uv_swap` (1, passed to the software decoder), `gating_en` (1:
clocks off while idle), `timeout_check_framend` (1: a frame end found at
the timeout completes the job), `timeout_check_framend_ok` (its counter),
`retrigger_cnt` (0: retries of a job that timed out or failed).
Accepted without effect: `timeout_damnit` (the vendor calls `damnit()`
on a timeout), `sim_chip`, `jpeg_support_ep_bs` (PCIe endpoint
bitstreams), `jpg_hal_debug_level`, and the AArch64 build's new ones:
`hw_dec_yuv422` (1: its engine decodes 4:2:2 through the work buffer;
4:2:2 always decodes in software here), `retrigger_cnt_dec`,
`retrigger_cnt_enc`, `hw_not_idle_cnt` (statistics, 0 here),
`stop_decode_trigger`, `stop_encode_trigger` (debug stops).

## /proc/kdrv_jpeg

`help`; `dbglevel` (r/w `jpeg_debug_level`); `job` (counters and the
queue; the vendor's `echo [chip]` is accepted); `rc` (rate control state
of the open encode channels); `timeout` (r/w, ms); `utilization` (busy %
over the period; write the period in s); `gating_en` (r/w); `sim` (the
vendor's file-based self-test: usage only, writes fail with
EOPNOTSUPP).

## Not implemented / differences from the vendor module

- Decoding: the vendor fails a picture the engine errs on; the open
  driver hands it to the software decoder. The vendor writes `FF D9` over
  the last two bytes of the caller's bitstream before parsing; the open
  driver leaves the JPEG alone. A wrapped (two-segment) bitstream is
  always decoded in software.
- OSG windows (set/get 5..7 / 1..3), slices, the second ("ring")
  bitstream buffer of an encode, source decompression (`src_cmps_en` is ignored with a
  warning), PCIe endpoint chips (`device-id` other than 0).
- The trigger keeps the two-argument form of the NA51068 header the
  open kflow uses (frame from `VDOJPGE_SET_JPEG_PARAM`); the vendor's
  is `(id, param, user_data)`. See docs/jpeg.md.
- The JPEG always starts at the buffer: the header is padded with a COM
  segment to align the scan, instead of shifting the JPEG by 1..3 bytes
  (`bs_offset`). A JFIF APP0 segment is included.
- A timeout aborts the DMA and soft-resets the engine; the vendor also
  cycles the engine clock and sleeps 50 ms. The vendor waits forever for a
  synchronous trigger; the open driver's waits are bounded by the job
  timeout.
- Frequency (`jpeg_set_config(1)`) is recorded, the clock's rate is left
  to the clock framework.
- The rate control's rho prediction (`jpgbrc_predict_quality`) is run and
  shown in `/proc/kdrv_jpeg/rc`, but does not set the tables (as in the
  vendor's BRC2 mode).

## Ported code

GPL code from the NS02501 (NT98533) HDAL SDK,
`code/hdal/drivers/k_driver/source/kdrv_builtin/nvt_jpg/`, in
[`jpg_logic.h`](jpg_logic.h): the standard tables and the encoder Huffman
tables in the engine's format (`nvt_jpg_header.c`), `jpgbrc_predict_quality`
and the QF table generation (`nvt_jpegbrc.c`), the quality scaling and the
BRC2 step rules (`nvt_jpg_enc.c`). The register layout follows NA51089's
`jpeg_reg.h`. Everything else is written from the vendor module's
behaviour (docs/jpeg.md).

## Tests

- `tests/kdrv_jpg_test.c` (`make test`): Q tables against the IJG
  formula for every quality, header writer (markers, lengths, alignment
  padding for every start address, 4:2:0 / 4:2:2 / Y only, DRI) and parser
  (round trip, every truncation, progressive, 12-bit, bad table classes,
  bad lengths), rho prediction, CBR / VBR, the encode register programming
  against a fake register file (LUT contents, sizes, padding, rotation
  offsets, rejected frames).
- `tests/kdrv_jpg_test.c` also checks the decode programming
  (`jpg_dec_program`) against a fake register file: the symbol, base
  index and mincode words (the Annex K luma DC as the vendor's builder
  gives them, every table's code lengths recovered), the quantisation
  order, frame size, addresses, line offsets, restart, bitstream window,
  CFG and interrupt bits, and the pictures the engine is refused.
- `tests/jpg_selftest/` (`jpg_selftest.ko`): in qemu-bench's `nt98331`
  machine, encodes a 320x240 NV12 gradient through the kdrv API (callback
  and synchronous), checks the JPEG structure, quality, rotation, rate
  control and error paths; decodes a q90 JPEG of it on the engine with no
  software decoder registered (pixels against the source: Y and CbCr
  within 1 there; against open_kdrv_jpgdec's IJG decoder on the same
  JPEG: Y identical, CbCr within 1), with a callback, a too-small buffer;
  a picture the engine fails on falls back to the software decoder; the
  decoder channel API with a stand-in software decoder. `dump=1` prints
  the first JPEG as hex for checking with a real decoder. Nothing has run
  on hardware.
