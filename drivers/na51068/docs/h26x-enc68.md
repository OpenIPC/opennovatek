# NA51068 H.264 / H.265 encoder

The video encoder of NA51068 (NT98321 / NT98323) as its vendor driver,
`hdal/kdrv_videoenc/h26xenc.ko` 0.2.76 (Xiongmai AHB80N16T-LM-V2 and
NBD80N32RA-KL; AHB80N04R-MH and AHB88N04R-LM carry builds of the same
version), programs it, compared with NA51103's `kdrv_venc.ko`
([../../na51103/docs/h26x-enc.md](../../na51103/docs/h26x-enc.md)).
Worked out from the two binaries, function by function (they share the
Novatek `nvt_vdocdc` code base and its symbol names), and from the GPL
headers of the NT9832x SDK v1.02.024
(`code/hdal/drivers/k_driver/source/kdrv_videoenc/vpu/inc/h26x_reg.h`,
`h26x.h`), which describe this engine.

**Verdict: the same engine generation as NA51103's.** Every register the
two drivers write for a picture -- source, reconstruction / reference,
side info, co-located MVs, row rate control, NAL lengths, BSDMA, the
bitstream, line offsets, FUNC / SEQ / PIC / QP / ILF / AEAD / DSF / GDR,
FRO, row RC, AQ, ROI, RDO, masks, OSG, tiles, the report -- is at the same
offset with the same fields, written by the same `h264/h265Enc_wrap*`
functions. open_h26xenc therefore compiles NA51103's open_kdrv_venc
sources (`../../na51103/kdrv_venc/`) with the differences below set by
[`h26xenc/venc68_chip.h`](../h26xenc/venc68_chip.h).

## The device

| | |
|---|---|
| Device tree | `h26xenc@fc600000`, `compatible = "nvt,h26xenc"`, `reg = <0xfc600000 0x10000>`, `interrupts = <0 7 4>`, `device-id = <0>`, `clock-frequency` |
| Clocks | `clk_get(NULL, ...)` of `venc_aclk`, `venc_mclk`, `venc_pclk` (all three prepared and enabled at probe, `h26xenc_clk_on`); `drivers/clk/novatek/na51068-clk.c` registers them |
| Windows | the wrapper at `+0x0000`, the codec at `+0x3000` (`h26xenc_engine_init`: `ioremap(base)`, codec = mapped + 0x3000) |

## The wrapper (`h26x_initWrap`)

`H26X_HW_WRP_REG` in the SDK's `h26x_reg.h`; the driver writes three
words once, at probe:

| Offset | Name | Value |
|---|---|---|
| 0x000 | CODEC_EN | 0x1000 |
| 0x014 | WRP_1_CFG | 0x1F |
| 0x020 | WRP_1_CACHE | 0x1000 |

The other words (DMA_WRP, DMA_AXI, WRP_0/2 config and cache, checksums,
debug) are left alone.

## Differences from NA51103

| | NA51103 (`kdrv_venc.ko`) | NA51068 (`h26xenc.ko`) |
|---|---|---|
| Register image | 0x020..0x445C | 0x020..0x1227 (`H26XRegSet`, `h26x_getHwRegSize` 0x1208); direct mode copies 0x020..0x1223 |
| Link list parts (`h26xEnc_wrapLLCmd`) | 0x020 140, 0x400 81, 0x550 32, 0x600 255, 0x9FC 54, 0x1000 143 words | 0x020 146, 0x400 81, 0x550 32, 0x600 252, 0x9F0 57, 0x1000 138 |
| Report dump | 85 words from 0xD14 | 87 words from 0xD14 (`CHK_REPORT[87]`); the bitstream length is report word 6 (`h26x_getBslen` reads 0xD2C) |
| List length | 716 words | 717 words |
| INT_EN at open (`h26x_open`) | 0x12101701 | 0x13101301 (bit 24, the TMNR compression error, on; bit 10 off) |
| INT_EN in a picture (`wrapSeqCfg`) | 0x10101701 | 0x10101301 (no frame time-out, bit 10) |
| FUNC_CFG0 bit 26 (H.264) | 1 | 0 |
| PIC_CFG bit 9 ("first pictures"), bits 10, 11 | set by `wrapPicCfg` | not written |
| H.264 wide search range (FUNC_CFG1 [25:22]) | width <= 2176 | width < 0x880 (<= 2175) |
| Interrupt bits 24 / 25 | source decompression error / low-latency overwrite | TMNR compression / decompression error (`h26x.h`) |
| TMNR | 0x1000..0x112C, dithering at 0x1124 | the same fields to 0x10CC and at 0x10F0..0x10F8, plus 0x10C4 / 0x10C8, a statistics buffer at 0x10E8, other reference-compression tables (0x10FC..0x121B), dithering at 0x121C..0x1224, other buffer sizes and defaults (below) |
| OSG window word 0 | bit 21 used | bit 21 not written |
| `/proc` | `kdrv_venc` | `kdrv_h26xe` (`info`, `dbglevel`, `utilization`, `job`, `chn_info`, `mem_pool`, `engine`, `auto_gate`, `show_param`, `enc_param`, ...) |
| Module parameters | `h26x_enc_set_info_pool`, `h26xe_clk` | `h26x_enc_disable_rotation` |

The link-list command format (op [31:28], job [27:20], offset / 4 [19:8],
count [7:0]; ops 0 start, 1 write, 2 dump, F end + next list), the
control registers (CTRL, INT, SRAM_CFG, LL_ADDR / LL_CFG / CUR_JOB at
0x010..0x018) and the start sequence (INT cleared with 0x11101711, SRAM_CFG
bit 31, CTRL bits 20 and 24, then bit 8) are NA51103's.

## TMNR

Worked out from `h26xEnc_wrapTmnrCfg`, `wrapTmnrInitCfg`,
`wrapTmnrFirstFrame`, `wrapDitherCfg`, `setTmnrInitCfg`,
`h26xEnc_queryTmnrPaBufSize` and `h26xenc_set_tmnr_param`, then checked
by running the vendor's h26xenc.ko on qemu-bench's nt98323 (OpenIPC 4.9
kernel, vendor kwrap / nvt_dmasys / nvtmem / log): one H.264 picture with
TMNR on through `kdrv_videoenc_*`, the registers the picture loaded read
back from the model and compared word for word with open_h26xenc's (with
reference compression on and off): equal but for buffer addresses and the
per-picture seeds.

| Offset | Fields |
|---|---|
| 0x1000..0x10C0 | NA51103's (`../../na51103/docs/h26x-enc.md`), the KDRV parameters mapped the same way |
| 0x10C4 / 0x10C8 | two 12-bit values each, [11:0] and [27:16] (0 by default; not reachable through KDRV) |
| 0x10CC | FCS: bit 0 on, [7:4] strength, [15:8] threshold |
| 0x10D0 / 0x10D8 | the TMNR luma (reconstruction = reference) |
| 0x10D4 / 0x10DC | its chroma |
| 0x10E0 / 0x10E4 | motion flags |
| 0x10E8 | statistics |
| 0x10EC | block sizes 16, 16, 4, 4 (bytes 0..3) |
| 0x10F0 | bit 14 first frame, [16:15], bit 17 error compensation |
| 0x10F4 | [30:16] the picture's seed (low 15 bits); bits 4, 8, 10 (with reference compression) |
| 0x10F8 | [3:0] the seed's low 4 bits |
| 0x10FC + 8i, +4 (i 0..15) | reference compression table A: two 16-bit values, then one |
| 0x117C + 4i (i 0..7) | table C: two 16-bit values |
| 0x119C + 8i, +4 (i 0..15) | table B: as A |
| 0x121C | dithering: bit 4 on, [7:5] Y, [10:8] Cb, [13:11] Cr bits |
| 0x1220 / 0x1224 | dithering seeds: the picture's seed (the vendor: jiffies, `h26xEnc_setRandomSeed`) |

The three tables are written only with reference compression on.

Buffers, one block (`queryTmnrPaBufSize`, `setTmnrInitCfg`; without the
encoder's reference FBC, which neither driver uses): luma `F` (H.264
ALIGN128(w) x ALIGN16(h), H.265 4096 a 64x64 CTB; 3/4 of the line with
reference compression), chroma `F / 2`, motion flags (H.264
ALIGN128(ALIGN4(((ALIGN16(w) x ALIGN16(h) >> 7) + 7) >> 3) x 8); H.265 32
a CTB, rounded to an even CTB count), statistics (H.264 ALIGN128(⌈mbw / 16⌉ x
⌈mbh / 16⌉ x 2 x 2 x 8), H.265 ⌈ctbw / 16⌉ x ⌈ctbh / 16⌉ x 8 x 8 x 8), in that
order. 320x240 H.264: 139008 bytes, 104448 with reference compression --
the vendor's figures. The vendor takes the block from the reference pool
(`VDOENC_SET_REF_BUF`) and turns TMNR off when none is free; open_h26xenc
allocates it.

Defaults (`h26xenc_reset_tmnr_param`, one table, unlike NA51103's two):
luma / chroma NR on, Y 3D 8 / 2D 16, C 3D 16 / 2D 16, blur 1, centre
weights zero on, residue thresholds Y 2 / C 1, motion k 8 / 8 everywhere,
y_base 146 147 107 110 102 104 104 104, y_std 20 70 70 70 70 50 28 18,
y_coefa 0, y_coefb 27 27 20 12 7 10 10 10, cb_mean 33 33 34 32 29 28 28
28, cb_std 10 9 10 10 9 9 9 9, cr_mean 23 23 25 23 20 20 21 21, cr_std
7 7 8 7 7 7 7 7, LUTs Y 2D / 3D-1 / C 2D 11 33 55 77, Y 3D-2 40 14 7 3,
C 3D 37 19 11 7, FCS off (4, 32), reference compression on, error
compensation on, dithering off (2, 1, 1).

## Memory

As NA51103's (its h26x-enc.md, "Memory"), with simpler sizes: a
channel's reference frame buffer is `h264Enc_queryPaMemSize(w, h)` /
`h265Enc_queryPaMemSize(w, h, tile_mode)` (`h26xenc_start_job`, the
channel's width and height whatever the rotation), and
VDOENC_GET_MEM_SIZE the larger of the two with no tile mode
(`h26xenc_get_mem_size`). With c = ceil(w / 64), A(x, a) = x rounded up:

    H.264: ceil(h / 16) * (A(4c, 32) + 64c) + A(w, 64) * A(h, 16) * 3/2 + 0x80
    H.265: A(w, 64) * A(h, 64) * 3/2 + r * c * 256 + 0x80 + r * A(8c, 32),
           r = ceil(h / 64) (tile modes add per-column buffers)

960x1080: H.264 1,636,480, H.265 1,634,304 bytes; 704x576: 636,032 /
634,592 -- under the AHB80N16T-LM-V2's Sofia's pool buffers (1,662,976,
647,168). open_h26xenc takes its frame-buffer blocks by these sizes
(`VENC_REF_SIZE_NA51068`, the host test checks the values and that a
block fits).

## Compressed (SCE) source

As NA51103's ([../../na51103/docs/h26x-enc.md](../../na51103/docs/h26x-enc.md),
"Compressed (SCE) source"): NA51068's kflow_videoenc.ko sets the frame's
"source compressed" word (+0x3C of its `KDRV_VDOENC_PARAM`; NA51103: +0x44)
for source format 0x11 and passes `enc_buf_param`'s line
offsets and chroma offset as they are; h26xenc.ko's `h26xenc_start_job`
copies it into `bSrcYDeCmpsEn` and `bSrcCDeCmpsEn`, and
`h264Enc_wrapPicCfg` / `h265Enc_wrapPicCfg` write them to FUNC_CFG0 bits 2
and 3 (H.265 clears both first), the line offsets / 4 to SRC_LOFS. No
other register, buffer or table. The AHB80N16T-LM-V2's Sofia codes its
streams from such buffers (960x1080 with line offsets 720, 704x576 with
528), which open_h26xenc refused as "bad frame" until it took SCE
sources (the shared kdrv_venc code, no chip difference).

## What open_h26xenc does about them

All of the above (`h26xenc/venc68_tmnr.c`, which NA51103's venc_codec.c
includes in place of its own TMNR code). Differences:

- The seeds are a value that changes per picture, not jiffies.
- The image is written whole in direct mode (one word more than the
  vendor's copy, inside the TMNR block).
- TMNR's buffers are driver memory (the vendor: the reference pool).

## The kdrv API

`kdrv_videoenc_open/close/get/set/trigger` and `rc_cb_init`, the
vendor's exports; the structures are NA51103's open headers, which are the
NA51068 SDK's `kdrv_videoenc.h` plus NA51103's additions appended to the
rate-control structures (key P period, weights, motion AQ, max frame
size) and `VDOENC_SET_INFO_BUF` at the end of the set ids. The open
modules (open_kflow_videoenc, open_nvt_vencrc) agree on them; NA51068's
vendor kflow_videoenc would pass the shorter rate-control structures.
