# open_kdrv_jpg (NA51068; vendor `hdal/kdrv_videojpeg/kdrv_jpg.ko` 1.00.022)

Driver for NA51068's JPEG codec, a Faraday FTMCP100 (`jpg@fac00000`,
`"nvt,nvt_jpg"`, SPI 26): JPEG encoding for open_kflow_videoenc and the
JPEG decode API for kflow_videodec, decoding baseline 4:2:0 pictures on
the engine and the rest in software. Registers, sequences and table
formats: [../docs/jpeg68.md](../docs/jpeg68.md). A different engine and a
different driver from NA51103's open_kdrv_jpg; what is shared is that
module's tables, quality scaling, header writer
(`../../na51103/kdrv_jpg/jpg_logic.h`) and the IJG decoder port of
NA51103's open_kdrv_jpgdec (compiled into this module: NA51068 has no
separate software-decoder module).

    insmod open_kdrv_jpg.ko         # vg_boot.sh: before h26xenc

## Encode

- `kdrv_videoenc_jpeg_open(chip, 0)` → `0x00420001` (engine 0 only);
  `close(id)`.
- `kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_CB_FUN (2), KDRV_CALLBACK_FUNC *)`:
  one callback for every caller (any id, as the vendor);
  `set(id, VDOJPGE_SET_JPEG_PARAM (3), KDRV_VDOJPGE_PARAM *)`: the 80-byte
  block for the next trigger, also one for every caller. Ids 0 and 1
  return -1, as the vendor's. `get` returns 0 and fills nothing.
- `kdrv_videoenc_jpeg_trigger(id, user_data)` queues the block set last;
  the callback gets `(KDRV_VDOJPGE_RESULT *{status 0 / 0xFFFF, job_id,
  bs_len}, user_data)` from the driver's workqueue, no lock held. With no
  callback set the trigger waits for the frame and, as the vendor, puts
  the JPEG's length in the stored block's `bs_size`.
- The frame: 4:2:0 at physical `y_addr` / `c_addr` with
  `y_line_offset`, in YUV420 MB (`in_fmt` `KDRV_JPEGYUV_FORMAT_420MB`:
  NV12 with the luma in 16x16 and the CbCr in 16x8 tiles, raster order):
  the engine reads the source in MB scan (FRAMEINFO1 bit 29, which the
  vendor's encode always sets), and NA51068's kflow_videoenc takes only
  that format for JPEG (`0x12`; open_kflow_videoenc built with
  `VENC_JPEG_MB` too); `encode_width` x `encode_height` (rounded up to 16),
  quality 1..100, restart interval, `rotation_type` 0 / 1 (90°
  counter-clockwise) / 2 (90° clockwise), into the bitstream buffer at
  `bs_addr_pa` (`bs_addr_va` for cache maintenance) of `bs_size` bytes.
  The buffer holds one complete JPEG from its first byte: header (SOI,
  DQT, SOF0, DHT, [DRI], SOS, no APP0, 589 / 595 bytes) and scan.
- A frame that fails (refused parameters, buffer full, FFD7 / VLD error,
  no interrupt in 2 s) completes with status 0xFFFF; the engine's DMA is
  reset.

## Decode -- the interface for kflow_videodec

[`include/kdrv_videojpeg/kdrv_videodec_jpeg.h`](../include/kdrv_videojpeg/kdrv_videodec_jpeg.h)
(NA51068's layouts; NA51103's open kflow_videodec uses another one):

    id = kdrv_videodec_jpeg_open(chip, 0x3300);     /* 0x00330001; other engines -2 */
    kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC /* 4 */, &cb);   /* one for all */
    KDRV_VDODEC_PARAM p = {                         /* 48 bytes, kept until the callback */
        .jpeg_hdr_addr = (UINT32)jpeg_va,           /* the JPEG, SOI first, kernel virtual */
        .bs_size       = jpeg_len,
        .y_addr        = (UINT32)out_va,            /* the output, kernel virtual */
        .raw_size      = out_size,                  /* >= W * H * 3 / 2 */
    };
    kdrv_videodec_jpeg_trigger(id, &p);             /* 0 queued, -1 refused, -2 bad id */
    /* cb.callback(&p, NULL), from the driver's workqueue, no lock held:
     *   p.errorcode  0, or 0xFFFF (not a JPEG, too large, buffer too small)
     *   p.uiWidth, p.uiHeight   the picture
     *   p.yuv_fmt    8 (NV12)
     *   p.bs_addr    jpeg_hdr_addr + the header's length (where the scan starts)
     * the output: Y with stride W = ALIGN16(uiWidth) for H = ALIGN16(uiHeight)
     * rows, CbCr (NV12, Cb first) right after it at y_addr + W * H --
     * c_addr is not used, as the vendor; the output's cache is cleaned. */
    kdrv_videodec_jpeg_close(id);

- Without a callback set, the trigger decodes before it returns (0, or -1
  with `errorcode` 0xFFFF).
- `set(id, VDODEC_SET_CB_FUNC, NULL)` clears the callback (the vendor
  refuses NULL and keeps the old pointer): kflow_videodec does this on
  unload, after its jobs have completed, so the driver never calls into
  an unloaded module. Later triggers decode synchronously.
- `kdrv_videodec_jpeg_get` returns 0 and fills nothing, as the vendor's.
- Baseline 4:2:0 pictures with Y on Huffman tables 0 and Cb / Cr on
  tables 1 (what the engine's fixed MCUTIR takes), a word-aligned JPEG and
  an output the CPU can translate to physical are decoded by the engine,
  programmed as the vendor does (docs/jpeg68.md: the multi-level Huffman
  tables, quantisation, the local DMA). Everything else -- progressive,
  other sampling, gray, odd table mappings -- and any picture the engine
  fails on goes to the software decoder (the IJG library), into a scratch
  buffer copied to the vendor's 16-aligned layout. Gray pictures come out
  as NV12 with neutral chroma (the vendor's engine path would use a
  stride aligned to 8 for them). `jpeg_hw_decode=0` (not a vendor
  parameter) decodes everything in software; `/proc/kdrv_jpg/cmd` counts
  the pictures the engine decoded.
- Pictures larger than 8192 pixels either way are refused.

## Module parameters, /proc/kdrv_jpg

`jpeg_debug_level` (2), `jpg_hal_debug_level` (2), the vendor's.
`/proc/kdrv_jpg`: `swgating` (r/w, 1: the engine clock off between
frames), `utilization` (busy % over the period; write the period, s),
`cmd` (counters), `help`.

## Not implemented / differences from the vendor module

- Gray pictures are decoded in software (the vendor's engine takes them,
  mode 0).
- `/dev/nvt_jpg0` (the vendor's test ioctls) is not created.
- FRAMEINFO4 is given the source's `y_line_offset` (the vendor writes the
  picture's width there, so a padded source buffer would be read wrong).
- A queue of 64 jobs (the vendor's queue size was not read); jobs of both
  kinds run one at a time.
- `in_fmt` 4:2:2 is coded as 4:2:0, as the vendor (it never looks at it).

## Tests

- `tests/kdrv_jpg68_test.c` (host): the decoder's multi-level tables
  against the words the vendor's driver stored (all four Annex K tables),
  a short and an over-full table, the decode programming against the
  window the vendor's driver left for the same JPEG (DMA chain, row
  offsets, VLDLUTR, frame size, header skip count), the decode set ids;
  the encoder's Huffman words against the vendor's tables, the quantisation words and their order (rotated or
  not), the header (589 / 595 bytes, no padding, no APP0), the encode
  programming against a fake register file (every table, the DMA chain,
  frame size and rotation bits, the VLC header bytes before the start),
  interrupt decoding, the decode path's scan offset.
- `tests/jpg68_selftest/` (target, before open_kflow_videoenc is loaded):
  encodes a 320x240 NV12 picture synchronously and with the callback,
  rotated both ways and with a restart interval, into a buffer too small,
  then decodes the JPEGs back (synchronously and with the callback, by the
  engine) and compares the luma with the source (mean difference < 6), a
  decode of garbage, the callback cleared. 29 checks; passes in
  qemu-bench's nt98323 and nt98321 with the `jpg68` model, which encodes
  and decodes (`qemu-smoke.sh` also checks that the decodes went through
  the engine). The vendor's kdrv_jpg.ko and this driver decode the same
  JPEG to the same pixels there. Nothing has run on hardware.
