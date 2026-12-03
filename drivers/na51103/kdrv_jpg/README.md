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
  `width`, `height`, `yuv_fmt`, `c_addr` filled in), the picture is decoded
  by the software decoder registered with `jpeg_register_func()`
  (`kdrv_jpgdec.ko`) on the workqueue, the callback gets a
  `KDRV_VDOJPGD_RESULT`.

## Exported symbols

All 18 of the vendor module:

| Symbol | |
|---|---|
| `kdrv_videoenc_jpeg_open(chip, engine)` | encode channel id, or -1 |
| `kdrv_videoenc_jpeg_close(id)` | 0 / -1 |
| `kdrv_videoenc_jpeg_set(id, parm, p)` | 0 freq, 1 info (accepted), 2 rate control `KDRV_VDOJPGE_RC`, 3 callback (`KDRV_CALLBACK_FUNC *`, all channels), 4 frame `KDRV_VDOJPGE_PARAM`; 5..7 OSG: -1 |
| `kdrv_videoenc_jpeg_get(id, parm, p)` | 0 rate control, 4 frequency, 5 chip info, 6 counters `{put, done, fail, timeout}`; 1..3 OSG: -1 |
| `kdrv_videoenc_jpeg_trigger(id, user_data)` | encode the channel's frame; 0 when queued, the callback gets `(KDRV_VDOJPGE_RESULT *, user_data)`; without a callback it waits (process context) |
| `kdrv_videodec_jpeg_open/close/set/get` | decode channels; set 4 callback; get 1 shift offset (`KDRV_VDOJPGD_SHIFT`), 3 chip info |
| `kdrv_videodec_jpeg_trigger(id, KDRV_VDOJPGD_PARAM *, user_data)` | software decode, see above; -1 when no decoder is registered |
| `jpeg_register_func(JPEG_SW_DEC_FUNC *)`, `jpeg_deregister_func()` | the software decoder (deregister waits for a decode in progress) |
| `jpeg_open/close(chip, engine, io_addr)` | 0 for this engine's register base, else -5 |
| `jpeg_get_bssize(io_addr)` | bytes coded so far / of the last frame |
| `jpeg_get_brcinfo(rho[7], io_addr)` | the rho counters |
| `jpeg_set_config(id, v)`, `jpeg_get_config(id)` | 0 check DMA idle before reset, 1 frequency (MHz, recorded), 2 (open only) register base |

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
bitstreams), `jpg_hal_debug_level`.

## /proc/kdrv_jpeg

`help`; `dbglevel` (r/w `jpeg_debug_level`); `job` (counters and the
queue; the vendor's `echo [chip]` is accepted); `rc` (rate control state
of the open encode channels); `timeout` (r/w, ms); `utilization` (busy %
over the period; write the period in s); `gating_en` (r/w); `sim` (the
vendor's file-based self-test: usage only, writes fail with
EOPNOTSUPP).

## Not implemented / differences from the vendor module

- **Hardware decoding.** The engine's decode mode (decode Huffman
  mincode/base-index tables, docs/jpeg.md) is not driven: there is no
  model of it in qemu to develop against. Decode jobs go to the
  registered software decoder; without one the trigger returns -1.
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
- `tests/jpg_selftest/` (`jpg_selftest.ko`): in qemu-bench's `nt98331`
  machine, encodes a 320x240 NV12 gradient through the kdrv API (callback
  and synchronous), checks the JPEG structure, quality, rotation, rate
  control, error paths and the decoder channel API; `dump=1` prints the
  first JPEG as hex for checking with a real decoder.
