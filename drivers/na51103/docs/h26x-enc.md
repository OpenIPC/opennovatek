# NA51103 H.264 / H.265 encoder

The video encoder of NA51103 (NT98331/NT98332) as its vendor driver,
`hdal/kdrv_videoenc/kdrv_venc.ko` (Xiongmai AHB80N04R-MH-V3 firmware,
Aug 2023), programs it. Worked out from that binary (the functions named
below are its symbols); open_kdrv_venc ([`kdrv_venc/`](../kdrv_venc/)) is
written from this description.

Lineage: the vendor driver is the Novatek "nvt_vdocdc" H.26x encoder code
of the NA51089 (nt9856x) / NT98528 generation, the same code base as the
NS02501 SDK's GPL `kdrv_builtin/nvt_vdocdc` (NT98533), whose function
names it shares (`h264Enc_wrapSeqCfg`, `h26x_setEncDirectRegSet`,
`h26xEnc_wrapLLCmd`, ...). NT98533's register map is a later, different
one; NA51089's (`kdrv_videocodec/vpu/inc/h26x_reg.h`) is close to
NA51103's up to about 0x1C0, but not the same: the side-info read address,
the ROI/RDO block and the report moved. Every offset below is from the
NA51103 binary, not from either header.

## The device

| | |
|---|---|
| Device tree | `venc@f0500000`, `compatible = "nvt,venc"`, `reg = <0xf0500000 0x8000>`, `interrupts = <0 7 4>`, `device-id = <0>` |
| Clock | `clk_get(NULL, "f0500000.venc")` (`"%08lx.venc"` of the register base); the rate comes from `h26xe_clk` or the `current_rate` of the `clk_venc0` node; `clk_enable` per job when `h26x_enc_auto_gating_clock` |
| Reset | software reset through CTRL, below; no reset controller |

## Registers

The window holds a wrapper at 0 and the codec at 0x3000 (all three
vendor builds: `h26x_open` takes the codec at window + 0x3000 and calls
`h26x_init_wrapper`, which writes wrapper 0x000 = 0x1000, 0x014 = 0x1F,
0x020 = 0x1000 before the codec is touched; NA51068's layout too).
Offsets below are the codec's, from 0xF0503000.

### Control

| Offset | Name | Fields |
|---|---|---|
| 0x000 | CTRL | bit 4 software reset (self-clearing, raises INT bit 28); bit 8 start; bit 12 busy; bit 16 DRAM burst 128 bytes (else 256); bit 20 BSDMA (header list) enable; bit 24 bitstream output enable; bit 27 DMA channel disable; bit 28 checksum enable; bit 29 codec clock enable; bit 31 APB clock enable |
| 0x004 | INT | status, write 1 to clear: bit 0 picture finished, 4 BSDMA, 8 error, 9 time-out, 10 frame time-out, 12 bitstream buffer full, 20 FBC (reference decompression) error, 24 source decompression error, 25 source low-latency overwrite, 28 software reset done, 30 DMA channel disabled |
| 0x008 | SRAM_CFG | [15:0] SRAM power cycles (50), bit 29 light sleep, bit 30 sleep down, bit 31 load the register image (set before every start) |
| 0x00C | VERSION | hardware version |
| 0x010 | LL_ADDR | the link list's physical address |
| 0x014 | LL_CFG | [7:0] jobs in the list, [15:8] dummy writes (0x10), [31:16] time-out (5000): `h26x_open` writes 0x13881000 |
| 0x018 | CUR_JOB | [15:0] the job the engine is at |
| 0x020..0x4458 | the register image | see below; 0x020 is INT_EN |
| 0xD00 | DBG_SEL | [15:8] debug select |
| 0xD08 | DBG2 | with select 0: the bitstream write pointer; `h26xEnc_getBsLen` takes it minus the burst length (128 or 256) as the bytes coded |
| 0xD14..0xE64 | REPORT | 85 words, below |

`h26x_open` (first open of the engine): CTRL |= bits 28, 29, 31; SRAM_CFG
cycles 50, no sleep; LL_CFG = 0x13881000; INT_EN = 0x12101701.
`h26x_reset`: INT_EN |= bit 28, CTRL |= bit 4, wait for INT bit 28.
The interrupt handler (`h26x_isr`) reads INT, writes the value back,
accumulates it and sets an event flag; `h26x_waitINT` polls INT & INT_EN.

### The register image

The driver builds every picture's registers in memory, `H26XRegSet`, whose
word *n* is the register at 0x020 + 4*n, 0x443C bytes. Direct mode
(`h26x_setEncDirectRegSet`, `h26x_enc_link_list=0`): INT = 0x11101711
(clear), SRAM_CFG |= bit 31, copy the image to 0x020..0x4458, CTRL |=
bits 20 and 24, then CTRL |= bit 8 (`h26x_start`).

The fields below, with the code that writes them (`seq` at set-up,
`pic` per picture). Offsets are register offsets. "H.264"/"H.265" columns
give the value the vendor uses.

| Offset | Name | Fields | Written by |
|---|---|---|---|
| 0x020 | INT_EN | 0x10101701 in each picture's image (finish, error, time-outs, buffer full, FBC error, reset) | seq |
| 0x024 / 0x028 | SRC_Y / SRC_C | source NV12 luma / chroma, physical | pic |
| 0x02C / 0x030 | REC_Y / REC_C | reconstruction | pic |
| 0x034 / 0x038 | REF_Y / REF_C | reference; the frame buffer the picture refers to. Without SVC / long-term references there is one frame buffer, REC == REF, updated in place (PIC_CFG bit 8); see "Temporal layers and the long-term reference" | pic |
| 0x03C / 0x040 | SRCOUT_Y / C | source output (TNR out), when PIC_CFG bit 7 | pic |
| 0x044 / 0x048 | COLMV_WR / RD | co-located MVs (H.264: one buffer for both; H.265: the rec / ref frame buffer's) | pic |
| 0x04C / 0x050 | SIDE_WR / SIDE_RD | side info of the rec / ref frame buffer | pic |
| 0x054 | H265 aux | H.265 only: one buffer a channel (purpose not established) | pic |
| 0x05C / 0x060 | RRC_WR / RRC_RD | row rate control statistics, a ping-pong pair per frame level, swapped after each picture | pic |
| 0x064 | QPMAP | user QP map, physical (FUNC_CFG0 bit 8 on) | pic |
| 0x068 | NAL_LEN | where the engine writes the NAL lengths | pic |
| 0x06C | BSDMA | the header list, below | pic (H.265: seq) |
| 0x070 | BSOUT | bitstream buffer | pic |
| 0x07C | BSOUT_SIZE | its size | pic |
| 0x080 | HDR_LEN | bytes of headers in the BSDMA list (H.265: each entry rounded to 4, plus 4) | pic |
| 0x084 | SRC_LOFS | source line offsets in words: Y [15:0], C [31:16] | pic |
| 0x088 | REC_LOFS | reconstruction line offsets in words: Y [15:0], C [31:16]; align64(width)/4 | seq |
| 0x08C | SRCOUT_LOFS | words, Y / C | pic |
| 0x094 | QPMAP_LOFS | QP map line offset in words | pic |
| 0x090 | SIDE_LOFS | H.264: (width+63)/64; H.265: align32(8 * ((width+63)/64)) / 4 | seq |
| 0x0A0 | FUNC_CFG0 | bit 0 H.264 (0 H.265); [2:1] codec mode 0; bits 2 / 3 luma / chroma source decompression (SCE, pic; see "Compressed (SCE) source"); bit 4 1; bit 5 fast search; bit 6 skip frame (pic); bit 7 FRO enable; [10:9] rotation; [12:11] gray; bit 12 PSNR statistics; bit 13 / 19 rec / ref FBC (pic); bit 15 NAL length report (H.265); bit 16 source output mode; bit 8 QP map; bit 17 source CbCr order: the vendor sets it from its `SourceCbCrIv` default (1), not from the frame; bit 18 HW padding; bits 20, 21 source direct from IME; bit 24 (H.265 pic); bit 26 1 (H.264); bit 27 (H.265: TU4 disable field) | seq/pic |
| 0x0A4 | FUNC_CFG1 | H.264: [23:22] and [25:24] search range = width <= 2176; bit 28 CABAC; bit 29 8x8 transform; bit 31 0. H.265: bit 0 TMVP; bit 1 1; bit 2 1; bit 5 1 (strong intra filter); [18:16] 6; bit 20 simple merge disable; [23:22], [25:24] = width <= 2176 ? 1 : width <= 2560 ? 0 : 2 | seq |
| 0x0A8 | SEQ_CFG0 | display width [15:0], height [31:16] | seq |
| 0x0AC | SEQ_CFG1 | coded width [15:0], height rounded to 16 [31:16] | seq |
| 0x0B4 | PIC_CFG | bit 0 P slice; bit 4 rec out, bit 6 side info out (both off for a picture nothing refers to); bit 5 col MV out (from the second picture, not for such a picture); bit 7 source out; bit 8 rec index == ref index (in place); bit 9 "first pictures" (pictures coded <= 1, <= 2 with SVC; H.265 also picture 4 with three layers, and picture `ltr_interval` with `ltr_pre_ref`); bits 10, 11 gray colour; [13:12] QP map mode; [31:16] MB / CTB rows a slice (slice split, `h26xEnc_wrapSliceSplitCfg`; 0 one slice) | pic |
| 0x0B8 | QP_CFG0 | slice QP [5:0]; Cb offset [13:8], Cr offset [21:16] (6-bit two's complement) | seq/pic |
| 0x0BC | QP_CFG1 | min QP [5:0], max QP [13:8] of the picture type | pic |
| 0x0C0 | ILF_CFG0 | H.264: bit 0 filter on (disable_db != 1), bit 2 disable_db == 0, [7:4] beta, [11:8] alpha. H.265: bit 0 filter on, bit 2 across slices, [7:4] beta, [11:8] tc, bit 12 across tiles, bit 16 SAO, 17 SAO luma, 18 SAO chroma, 20 SAO, 21 SAO, [27:24] 4 with SAO | seq (pic: off for a skipped frame) |
| 0x0C4 | ILF_CFG1 | H.265: SAO chroma weights, Cb [13:0], Cr [29:16]: (lambda[type][QP] / w[QP + 12 - QPc(QP + offset)] + 2) >> 2, with the vendor's lambda table (I and P, 52 entries each) and w[i] = 8192 * 2^(i/3) | pic |
| 0x0C8 | AEAD_CFG | H.264: [13:10] log2_max_frame_num, [31:28] log2_max_poc_lsb (raw values). H.265: [25:24] QP map unit, bit 26 cu_qp_delta | seq |
| 0x0CC | DSF_CFG | H.265: [12:0] col MV distance scale (256 = 1:1, else the spec's DistScaleFactor from the POCs, `h265Enc_modifyRefFrm`), bit 16 the reference is the long-term frame buffer, bit 17 the co-located picture's reference was long-term, bit 20 1 | pic |
| 0x0D0 | GDR_CFG0 | H.265: [31:16] height in CTBs | seq |
| 0x0D8..0x128 | FRO_CFG | forward quantisation rounding, below | seq |
| 0x12C..0x16C, 0x568 | RRC | row-level rate control, below | seq/pic |
| 0x174..0x1B8 | AQ | adaptive quantisation, below | seq/pic |
| 0x1BC | | [13:12] (motion AQ) | pic |
| 0x1C0 | SCD (H.265) | [12:8] 11 | seq |
| 0x1CC / 0x1D0 | VAR_CFG | [11:1] threshold, [19:12] AV min, [27:20] AV max, [31:28] delta; [7:0] I range delta, [15:8] P range delta, [17:16] merge | seq |
| 0x1D4 | IME (H.265) | bit 0, [25:1] IME scales 64C/64P/32C/32P/16C | seq |
| 0x1D8 | SCD_CFG | [13:0] threshold, [17:16] scene change sc, bit 20 stop, [25:24] override row RC | seq |
| 0x1DC | | [11:10] (RDO) | seq |
| 0x1E0 | ROI_CFG0 | bit 0 any ROI window on; [19:16] ROI windows (10) | seq/pic |
| 0x1E4 + 8i | ROI window i (0..9) | word 0: start x [8:0], start y [20:12] in 16x16 blocks, QP [29:24] (6-bit, delta or fixed by mode); word 1: end x [8:0], end y [20:12] (start + size rounded up), mode [31:24]; zero when off (`h26xEnc_wrapRoiCfg`) | pic |
| 0x234..0x244 | RDO_CFG | rate-distortion tuning, below; H.264 0x234 [19:4] the slopes of the picture type | seq/pic |
| 0x400..0x540 | mask | privacy masks, below | pic |
| 0x600..0x71F, 0xA88..0xA90 | OSG | on-screen graphics windows and RGB-to-YUV matrix, below | pic |
| 0x550 / 0x554 / 0x560 | TILE | H.265 tiles: [2:0] tile count - 1; tile widths [15:0], [31:16]; side info line offset | seq |

### Temporal layers and the long-term reference

`KDRV_VDOENC_INIT.e_svc` (1: two temporal layers, 2: three), `ltr_interval`
and `ltr_pre_ref` (h264/h265enc_set_feature: SVC over 2 is turned off; the
interval off unless below the GOP, and 1 with `ltr_pre_ref` off;
`multi_layer` gives H.265 temporal sub-layers in the VPS/SPS and NAL
headers, else every temporal id is 0). The picture order is the NS02501
SDK's (h264enc_int.c / h264enc_header.c / h265enc_int.c / h265enc_header.c,
GPL), as NA51103's binary has it; where they differ the binary is followed
(below).

Frame buffers, each with its side info (H.265: and its co-located MVs):
ST0, LT (with a long-term interval), ST1 (three layers); a picture nothing
refers to has index "none", which writes no reconstruction (PIC bits 4, 5,
6 off) and aliases ST0. `h264/h265Enc_modifyRefFrm` per picture:
ref = (the last reconstruction went to LT) ? LT : (last rec == none ? ST0 :
last rec); rec = ST0, or none for the top layer (H.264 nal_ref_idc 0;
H.265 the 1x layer with SVC); three layers: POC % 4 == 2 records into ST1,
POC % 4 == 3 refers to ST1; a key picture (POC % interval == 0) refers to
LT and records into LT with `ltr_pre_ref` (or at the IDR), else into ST0.
The vendor's VDOENC_GET_MEM_SIZE ignores `svc_layer` and `ltr_interval`
(one frame buffer, see "Memory"); open_kdrv_venc multiplies by the frame
buffers they need, 1 + (svc == 2) + (ltr != 0).

H.264 (`h264Enc_encSliceHeader`): sPoc counts pictures (mod
2^log2_max_poc), frame_num counts reference pictures, max_num_ref_frames =
1 + (svc == 2) + (ltr != 0). With rp = sPoc % interval (sPoc without one):
nal_ref_idc 3 IDR, 2 I; P: 1 without SVC; with SVC 0 for odd rp, rp % 4
== 2: (ltr && svc 1) ? 1 : (svc 1 ? 3 : 2) - (ltr != 0), rp % 4 == 0:
(svc 1 && ltr) ? 1 : 3; a key P (ltr, rp == 0) 2. List modification of a
P slice: a key P long_term_pic_num 0; three layers at rp % 4 == 0
abs_diff_pic_num_minus1 1 (long-term 0 at sPoc 4 without pre-ref). An
IDR is long-term (long_term_reference_flag) with an interval and no
pre-ref; with pre-ref the picture at sPoc % interval == 1 << svc marks
the key picture long-term (MMCO 3, difference_of_pic_nums_minus1 =
(svc == 2), index 0).

H.265 (`h265Enc_initCfg`, `preparePicCfg`): "layers" = 1 without SVC and
long-term, else svc + 2 + (ltr != 0); temporal ids IDR 0, long-term 1,
4x / 2x / 1x layers above (init_tid), assigned in the order 1x 2x 1x 4x
after each IDR / key picture. Short-term RPS in the SPS: {-1}, {-2}
(two layers), {-1,-3}, {-4} (three), and with a long-term interval one
more with no pictures (only the long-term one); long_term_ref_pics_present
with an interval; sps_max_dec_pic_buffering = 2 (3 with three layers) +
long-term. The slice's RPS index and whether the long-term picture is
used follow `h265Enc_preparePicCfg`. Every P slice of a long-term stream
lists the long-term picture (num_long_term_pics 1, its POC lsb, used flag)
-- NA51103 has no "first picture" exception, unlike the NT98533 source.
The long-term POC is updated after a key picture with pre-ref, else after
the IDR (`h265Enc_updateLtPOC`). nuh_temporal_id_plus1 is 1 without
`multi_layer`; with it the vendor folds IDR and base layer together when
there is no long-term layer.

Results (`h26xenc_sync_job`): slice type key P for a P picture with
interval and POC % interval == 0; `svc_layer` = e_svc for I and key P
pictures, else e_svc - the picture's SVC label (H.264: 1 for nal_ref_idc
0 pictures, H.265: en2x + en4x for the 1x layer; 1 for POC % 4 == 2 with
three layers). Rate control is told `uiLTRFrame` (POC % interval == 0) and
`uiSVCLayer` (`h26xEnc_getRcQuant`: the H.264 label from the POC; H.265
compares its internal layer count, so it passes POC & 1 without SVC and
0 with it).

Not copied: H.264 with `ltr_pre_ref` and an interval <= 1 << svc never
reaches the marking picture, and its key P slices name a long-term picture
that was never marked (ffmpeg: "reference picture missing during
reorder"); open_kdrv_venc refers those to the IDR (pre-ref off).

### OSG (on-screen graphics) and masks

The encoder blends up to 8 graphics windows and 8 privacy masks into the
source while coding (Xiongmai's time/channel-name OSD). The vendor keeps
each set call in the channel and programs all of them at the next picture
(`h26xenc_start_job`, flags 0x2000 / 0x4000), with these checks: OSG
window index 0..7, type 0 or 2..6 (1 refused), line offset a multiple of
4, an enabled OSG-mode window needs a graphic; mask index 0..7, line hit
0..2, palette 0..7 unless mosaic, mosaic block square 8/16/32/64; a window
reaching past the picture is left out at the picture.

| Offset | Fields |
|---|---|
| 0xA88 + 4r (r 0..2) | RGB to YUV matrix row r: [7:0], [15:8], [23:16] (signed); vendor default (38,75,15), (-22,-43,65), (65,-55,-11) |
| FUNC_CFG1 bit 31 | OSG chroma alpha (`ChromaAlpha`, 1), once OSG is used |
| 0x600 + 36i | window i word 0: bit 0 on, bit 1 colour key on, [3:2] mode (0 graphic, 1 mask), [6:4] type, bit 7 key alpha on, [13:8] QP delta, bit 24 UV type |
| +4 | graphic address (physical), only when on in graphic mode, else 0 |
| +8 | width [12:0], height [28:16] |
| +12 | x [12:0], y [28:16] |
| +16 | background alpha [7:0], foreground alpha [15:8], mask type bit 16 (hollow), border [18:17], line offset in words [31:19] |
| +20 | mask colour: Cb [7:0], Y0 [15:8], Cr [23:16], Y1 [31:24] |
| +32 | colour key: B [7:0], G [15:8], R [23:16], alpha [31:24] |
| 0x400 | masks: [2:1] 1, bit 3 any mask on, bits 4..11 mask i on, mosaic block width [23:16] / height [31:24] (default 16) |
| 0x404 + 36i | mask i: [1:0] mosaic, [6:4] palette, [8:7] line hit, [24:16] alpha (256 for 0, else 255 - alpha) |
| +4 + 8k, +8 + 8k | edge k (k 0..3) from point k to point k+1 as a*x + b*y + c: a = y_k - y_k+1 [15:0], b = x_k+1 - x_k [31:16]; c = y_k+1 * x_k - y_k * x_k+1 [29:0], [31:30] 1 for line hit 0 or 2 |
| 0x524 + 4p | mask palette p: Y [7:0], Cb [15:8], Cr [23:16]; the vendor writes Cb and Cr swapped when `SourceCbCrIv` is 1 (default) |

`VDOENC_SET_OSG_PAL` is not supported by the vendor (it logs and returns
0); the KDRV structures (`KDRV_VDOENC_OSG_WIN`, `_MASK_WIN`, ...) are the
vendor's byte for byte.

### Row-level rate control

Per picture (`h26xEnc_wrapRowRcPicUpdate`). Until `VDOENC_SET_ROWRC` the
vendor leaves it off (0x12C has only bit 0 and the initEncoder constants:
min cost threshold, zero-bit mode, start index); a SET_ROWRC starts from
its parameter defaults (`enc_row_rc_syntax`: on, weights I 0 / P 4, scale 4, QP range I 2 / P 4,
step 1, QP 1..51, ND range / step 1; min cost threshold 9 (H.264) / 7
(H.265), zero-bit mode 4, start index 511 from `h264/h265Enc_initEncoder`):

| Offset | Fields |
|---|---|
| 0x12C | bit 0 1; bit 1 on (only with a rate control target and more than 4 pictures coded); [7:4] weight; [10:8] scale; [15:12] QP range; [19:16] QP step (I or P); [23:20] min cost threshold; [26:24] zero-bit mode; bit 27 new mode (0) |
| 0x130 | picture QP [5:0], min [13:8], max [21:16], start index [30:22] |
| 0x134 / 0x138 / 0x13C | planned stop / top / bottom bits: target * 5 / 800, target / 8, (97 * target + 50) / 800 (H.265: target less the level's bias) |
| 0x140, 0x568 | the frame level's reference coefficients (report word 21 low / high half) |
| 0x144..0x150 | its frame cost and complexity (report words 14..17) |
| 0x154 | ND range [3:0], step [11:8] |
| 0x158..0x16C | new-mode thresholds (0 here) |

The target is the rate control's `uiPredSize`, the frame level its
`uiFrameLevel` (also choosing one of 6 RRC buffer pairs). After a picture
the level's bias becomes (8 * bytes - report word 10 + bias) / 2; all
biases are cleared when a picture misses its target by 2x.
`VDOENC_SET_ROWRC` sets enable, ranges, steps (<= 15) and QPs (<= 51).

### AQ

| Offset | Fields |
|---|---|
| 0x174 | bit 0 on, IC2 [11:4], strength of the picture type [15:12], max delta QP [20:16], min delta QP [28:24] |
| 0x178 | Aslog2 [5:0] (the last report's word 23 averaged: H.264 over MBs, H.265 over 16/32/64 blocks by mode and depth), depth [9:8], plane x [13:12], plane y [17:16] |
| 0x17C..0x1B4 | 30 thresholds, two 10-bit values a word |
| 0x1B8 | bit 0 mode; H.265: 32x32 [7:4] and 16x16 [11:8] strengths |

Vendor defaults (`enc_aq_syntax`): on, mode 1, IC2 59, strengths I 2/2/1,
P 2/2/1, delta QP -8..8, Aslog2 36, depth 2, plane 3/3, thresholds -120,
-112 .. -8, 7, 15 .. 119. `VDOENC_SET_AQ`: strengths 1..8 (the 32x32 ones
follow, `gEncAQ32Sync64`), max delta 0..15, min -15..0, depth <= 2, the
table.

### TMNR (source noise reduction)

`VDOENC_SET_TMNR_EN` (a UINT32), `VDOENC_SET_TMNR_PARAM`
(`KDRV_VODENC_TMNR_PARAM`, `h26xenc_set_tmnr_param`), `GET_TMNR_EN`,
`GET_TMNR_PARAM`, `GET_TMNR_MEM_SIZE`. Until one of them is called the
vendor leaves the TMNR registers alone (0); afterwards each picture
carries them (`h26xenc_start_job` with flag 0x8000:
`h26xEnc_setTmnrInitCfg`, `setTmnrCfg`, `setTmnrDitherCfg`; per picture
`h26xEnc_wrapTmnrFirstFrame`). Its parameter block defaults are the
vendor's second table (`gTMNRDefaultParamSet` = 1), copied into each
channel; the reference compression tables (`gEncTmnrYccCfg`) and
dithering (`gEncTmnrDitheringCfg`) likewise.

Buffers (one set, the reconstruction is the reference, in place): motion
flags (H.264 2 bytes an MB, H.265 32 bytes a CTB, rounded to 128), then
luma (H.264 align128(width) x align16(height), H.265 64x64 blocks of 4096
bytes; with reference compression 3/4 of the line), then chroma (half;
none for gray). `GET_TMNR_MEM_SIZE` gives the larger of the codecs'
(`h26xEnc_queryTmnrPaBufSize`). open_kdrv_venc allocates them while TMNR
is on (driver memory).

| Offset | Fields (KDRV name) |
|---|---|
| 0x1000 | bit 0 luma_dn_en, 1 chroma_dn_en, 2 small_vibrat_supp_y_en, 3 center_wzero_y_2d_en, 4 _3d_en, [7:6] blur_str_y, [10:8] avoid_residue_th_y, [14:12] avoid_residue_th_c, [23:16] (0), [31:24] (80) |
| 0x1004 | motion_level_th_y_k1 [7:0], _y_k2 [15:8], _c_k1 [23:16], _c_k2 [31:24] |
| 0x1008 | bit 0 TMNR on; bit 1 (1); 2, 3, [5:4], 6 (0); bit 7 first frame (1 at the first picture after a TMNR set or set-up); 8, 9 (0); bits 16, 17 (1, set when reference compression is set); bit 18 ref_cmpr_en |
| 0x100C | nr_str_y_3d [7:0], nr_str_c_3d [15:8], nr_str_y_2d [23:16], nr_str_c_2d [31:24] |
| 0x1010 + 8k | y_base[k] [15:0], y_std[k] [31:16]; +4: y_coefa[k] [7:0], y_coefb[k] [31:16] |
| 0x1050 + 4k / 0x1070 + 4k | cb_mean[k] / cr_mean[k] [15:0], cb_std[k] / cr_std[k] [31:16] |
| 0x1090, 0x109C, 0x10A8, 0x10B4, 0x10C0 | lut_y_2d, lut_y_3d_1, lut_y_3d_2, lut_c_2d, lut_c_3d, a byte each |
| 0x1094 | motion_level_th2_y_k1 [7:0], _k2 [15:8]; 0x1098: two bytes (16, 16) |
| 0x10CC | bit 0 tmnr_fcs_en, [7:4] tmnr_fcs_str, [15:8] tmnr_fcs_th |
| 0x10D0 / 0x10D4, 0x10D8 / 0x10DC | the TMNR reconstruction Y / C, its reference Y / C (the same) |
| 0x10E0 / 0x10E4 | motion flags (written, read: the same) |
| 0x10EC | four bytes (16, 16, 4, 4) |
| 0x10F0 | bit 14 first frame, [16:15] (0), bit 17 err_compensate |
| 0x10F4, 0x10F8, 0x10FC..0x1110 | reference compression: [30:16] / [3:0] two values, bits 4, 8, 10; 8 bytes and 16 5-bit values (the YCC tables), only with ref_cmpr_en |
| 0x1124 | dithering: bit 4 enable, [7:5] Y, [10:8] Cb, [13:11] Cr bits; 0x1128 / 0x112C seeds |

Vendor defaults: luma and chroma on, Y 3D 8 / 2D 12, C 3D 8 / 2D 20, blur
1, centre weights zero on, residue thresholds 1, Y k 5/8, th2 5/8, C k 5/8,
y_base 256, y_std 54 65 54 43 37 32 32 32, y_coefa 12, y_coefb 66 77...,
cb_mean 74 74 74 74 73 72 72 72, cb_std 44 60 63 52 49 47 47 47, cr_mean 41
41 41 41 40 40 40 40, cr_std 42 52 45 45 42 42 41 41, LUTs Y 2D / C 2D 11
41 68 96, Y 3D-1 11 33 55 77, Y 3D-2 / C 3D 40 14 7 3, FCS off (0, 0),
reference compression on, error compensation on, dithering off (Y 2, Cb
1, Cr 1). The qemu model does not do TMNR.

### User QP map

`VDOENC_SET_QPMAP` (`h26xEnc_wrapUsrQpCfg`): FUNC_CFG0 bit 8 on, 0x064 the
map (two bytes per 16x16 block, physical; refused without one), 0x094 its
line offset in words, PIC_CFG [13:12] the mode.

### GDR (gradual decoder refresh)

`VDOENC_SET_GDR` {enable, period, number} (`h26xEnc_setGdrCfg`,
`h26xEnc_wrapGdrCfg`): from a start picture on, `number` MB (H.265: CTB)
rows a picture are coded intra, top to bottom, one band a picture; when
the band reaches the bottom the next sweep starts `period` pictures after
the previous start. An I picture puts the start `period` pictures on and
makes its QP the refresh QP.

| Offset | Fields |
|---|---|
| 0x0D0 | bit 0 refresh on, bit 1 refresh QP on, [7:2] refresh QP (only on pictures of a sweep, else 0) |
| 0x0D4 | first row [15:0], end row [31:16] |

### Slice split

`VDOENC_SET_SLICESPLIT`: PIC_CFG [31:16] rows a slice; the driver writes
one slice header per slice (first MB / slice_segment_address of the CTB)
and one BSDMA entry each, the parameter sets in front of the first.

### Defaults the vendor programs

At a channel's first job (`h26xenc_start_job` after `h26x*Enc_initEncoder`)
the vendor applies its parameter defaults, the `enc_*_syntax` tables
behind `/proc/kdrv_venc/param/*` (`h26xenc_param_init`): `h264Enc_setRdoCfg`,
`h264Enc_setFroCfg` (H.265: `h265Enc_InitRdoCfg`, `h265Enc_setFroCfg`),
`h26xEnc_setVarCfg`, `h26xEnc_setScdCfg`, `h26xEnc_setPSNRCfg`. Packed as
its wrap functions pack them:

| Offset | H.264 | H.265 |
|---|---|---|
| 0x0D8..0x110 | 0x0060c0fa 0x002180f3 0x000000d2 0x0000008c 0x0021c0ff 0x002180f3 0x000000ff 0x000000d2 0x0030f0ff 0x0030c050 0x007060f0 0x00000096 0x3c55dbee 0x5555dbe3 0x4b553cff | 0x00e060ff 0x0060c0ff 0x00e080c0 0x006100b8 0x0060c0ff 0x002180ff 0x006100a4 0x0022009c 0x00e080a0 0x00610098 0x00610094 0x0022008e 0x9ca4ffff 0x848cf0f5 0x72787c84 |
| 0x114..0x128 | | 0xff1e30ff 0xff0230ff 0x940240b0 0xfa0e0cff 0x8c1e40a8 0x7e0e109a |
| 0x1CC / 0x1D0 / 0x1D8 | 0x0ff1f014 / 0x00020000 / 0x00013fff | same |
| 0x1D4 | | 0x00fc771c |
| 0x234..0x244 | 0x55500001 (+ slopes I 5,5,5,0, P 5,5,5,5 in [19:4]) 0x45080808 0x00000808 0x00080505 | 0xe73bdef5 0x3ffffffc 0x00007fff 0 0 |

The parameter names (`RdoEnable`, `Slope0`, `DC_0`, `AVMin`, `ScdThd`, ...)
and their defaults are in the vendor's tables; in the H.264 FRO, `DC_x` are
9-bit values, `AC/ST/MX` bytes.

Row-level rate control and AQ are on by default too (sections above).
LPM, RND, JND, BGR, GDR, motion AQ, OSG, mask, TMNR default off.

### SET_INIT checks (`h264enc_set_feature`)

Pictures from 208x144 up to `h26x_enc_max_width/height` (width rounded to
16); GOP over 4096 becomes 30; H.264 `disable_db` 2 or more becomes 0;
deblocking and chroma QP offsets clamped to -12..12; SVC layer over 2 and
rotation over 3 are turned off; a long-term interval not below the GOP
(or 1 with `ltr_pre_ref`) is turned off. With rotation 1/2 the coded size
is the source's transposed (width rounded to 16 from the source height).
The vendor's `FBCEnable` default (1) turns reference compression on
regardless of `bFBCEn`.

### Rotation

`KDRV_VDOENC_INIT.rotate` 1 (counter-clockwise) or 2 (clockwise): the
coded picture is the source transposed: coded width = align16(source
height), display width = source height, height = source width
(h264/h265enc_set_feature); FUNC_CFG0 [10:9] = rotate
(h264/h265Enc_wrapSeqCfg); the source registers (addresses, line
offsets) stay the source's, the engine reads it rotated. Everything else
(SEQ0/SEQ1, reconstruction line offsets, side info, slices, GDR, OSG and
mask coordinates, TMNR sizes) follows the coded size. 3 is accepted as is
(FUNC_CFG0 3, size not transposed); over 3 off.

The other rotation-looking code in the vendor's initCfg / initEncoder /
getPaMemSize -- reconstruction line offsets of ((height+15)>>2)&~3 words
(luma) and ((height+15)>>3)&~1 (chroma), frame buffers of line offset x
align64(width), a side-info buffer per frame buffer -- is conditioned on
H264ENC_INIT word 0x18, which h264enc_set_feature fills from
`gEncFeature.FBCEnable` / `bFBCEn` (KDRV_VDOENC_INIT +0x98): the layout
of compressed (FBC) references, not of rotation. Without FBC (this
driver) the line offsets are align64(coded width) / 4 for both planes,
rotated or not. VDOENC_GET_MEM_SIZE has no rotation field: open_kdrv_venc
covers its blocks in either orientation.

### Compressed (SCE) source

HDAL's YUV420 SCE buffers (`HD_VIDEO_PXLFMT_YUV420_NVX3`, em / vpd
buffer type 0x11; the capture writes them, `SUBCH` bit 8) are coded
straight from their compressed form: the engine decompresses the source
as it reads it. The chain, from the binaries:

- kflow_videoenc.ko (the job scheduler) takes source format 0x10 or 0x11
  for H.264 / H.265, anything else "encode not support source format".
  Its frame for kdrv (`KDRV_VDOENC_PARAM` of the vendor's layout) gets the
  job's address, the chroma at that + `enc_buf_param.source_chroma_offset`,
  `source_y_line_offset` / `source_c_line_offset` as they are (no
  defaults, no SCE arithmetic; the same offsets again as the source output
  ones), and one word "source compressed" = `src_fmt == 0x11`. The
  AHB80N16T-LM-V2's Sofia sends a 960x1080 SCE picture with line offsets
  720 / 720 and the chroma 720 x 1080 bytes on, a 704x576 one with 528 and
  528 x 576: HDAL's `FORMAT_SIZE_YUV420_SCE` line, 3 bytes for every 4
  pixels of the width rounded up to 32, then up to 16.
- kdrv_venc.ko (`h26xenc_start_job`) copies that word into both
  `bSrcYDeCmpsEn` and `bSrcCDeCmpsEn` of the picture's `H264ENC_INFO` /
  `H265ENC_INFO` (the NA51068 SDK's `h264enc_api.h` names the fields),
  next to the addresses and line offsets; `kdrv_videoenc_trigger` checks
  nothing about them.
- `h264Enc_wrapPicCfg` / `h265Enc_wrapPicCfg` write FUNC_CFG0 bit 2 =
  `bSrcYDeCmpsEn`, bit 3 = `bSrcCDeCmpsEn`, SRC_Y / SRC_C and SRC_LOFS
  (line offsets / 4) exactly as for a plain source.

Nothing else: no side-info buffer, no decompression tables or stripe
sizes (the SDK's `KDRV_H26XENC_SRC_COMPRESS_INFO` and `KDRV_VDOENC_SDC`
are the 520-generation's and unused here), no change to the coded size,
reconstruction or anything sequence-level. INT bit 24 is the engine's
source decompression error; the vendor does not enable it (INT_EN
0x10101701). NA51068's h26xenc.ko does the same with the same bits
([../../na51068/docs/h26x-enc68.md](../../na51068/docs/h26x-enc68.md)).

open_kdrv_venc does the same from `KDRV_VDOENC_PARAM.src_cmps_en` (what
open_kflow_videoenc sets for format 0x11). Its trigger check holds the
luma line offset against a compressed line (3/4 of the width rounded up
to 32) instead of the width for such a source; direct (D2D) and source
output are still refused.

### Sequence set-up (`h264Enc_wrapSeqCfg`, `h265Enc_wrapSeqCfg`)

The fields marked seq above; the H.264 values come from `h264Enc_initCfg`:
profile 66/77/100, CABAC from the entropy setting, 8x8 transform for High
only, direct 8x8 for Main/High, log2_max_frame_num from 4096,
log2_max_poc_lsb from 2 * GOP - 1 (clamped 4..16), one reference.
H.265 (`h265Enc_initCfg`): CTB 64, CU 16..64, TU 4..32, one short-term
RPS (delta -1), DPB 2, TMVP on, strong intra smoothing on, cu_qp_delta on
(depth from the QP map unit), SAO from the set-up, weighted prediction off.

### A picture (`h26*Enc_prepareOnePicture`, `h26*Enc_wrapPicCfg`)

1. Picture type: IDR at the first picture, every GOP pictures, and after
   `VDOENC_SET_RESET_IFRAME`; P otherwise (types: P 0, I 2, IDR 3).
2. QP: from the rate control hooks (`h26xEnc_getRcQuant` → `g_rc_cb`), or
   the initial I / P QP.
3. Headers into the channel's header buffer (`h264Enc_encSliceHeader` /
   `h265Enc_encSliceHeader`): on an IDR the parameter sets, then the slice
   header, Annex B (4-byte start codes), emulation prevention applied.
4. The BSDMA list and the picture registers into the image.
5. Direct mode: the image to the registers, start. Link-list mode: the
   job's list, LL_ADDR, LL_CFG[7:0] = jobs, CTRL bits 20/24, start.
6. Interrupt: finish (bit 0), or buffer full / error / time-out.
7. The report (`h26x_getEncReport`: 0xD14, 85 words; in link-list mode the
   list dumped it to memory), the result, rate control update.

### The BSDMA header list

The engine codes slice data only; the driver writes everything in front
of it. 0x06C points at a list:

    word 0       entry count
    word 1 + 2i  header address (physical)
    word 2 + 2i  length in bytes [27:0], bits used in the last byte [31:28]

The entries are contiguous in one header buffer (`h26x_setBSDMA` adds each
length to the address). Entry 0 holds the parameter sets (IDR) and the
first slice header. H.264 has one entry a slice; with CAVLC the slice
header ends mid-byte and [31:28] says how many bits of the last byte are
used — the engine goes on from there (with CABAC the driver pads with
cabac_alignment_one_bit, [31:28] = 8). H.265 slice headers end with
byte_alignment(); the list has one more entry, 1 byte, at the end of the
headers (length 1 | (address & 1) << 20). The engine streams the entries
out ahead of each slice's data, so the bitstream buffer holds
`(VPS) SPS PPS slice` on an IDR.

### Link lists (`h26xEnc_wrapLLCmd`, `h26x_setEncLLRegSet`)

A command word is op [31:28], job id [27:20], register offset / 4
[19:8], count [7:0] (`set_ll_cmd`). A job's list:

    0x0 job start
    0x1 140 words to 0x020    (image 0x020..0x24C)
    0x1  81 words to 0x400    (OSG)
    0x1  32 words to 0x550    (tiles)
    0x1 255 words to 0x600
    0x1  54 words to 0x9FC
    0x1 143 words to 0x1000
    0x2  85 words from 0xD14, next word: where to write them (the report)
    0xF job end, next word: the next job's list or 0

716 words; the report buffer follows the list. Up to `h26xenc_max_ll_num`
jobs are chained (the 0xF command's next word); the interrupt comes after
the last. Start: INT = 0x11101711, SRAM_CFG |= bit 31, LL_ADDR = list,
LL_CFG [7:0] = job count, CTRL |= bits 20, 24, then bit 8.

### The info buffer

`VDOENC_SET_INFO_BUF` (id = chip): the vendor's info buffer pool for
`h26x_enc_set_info_pool=1` (its channels' headers, lists and reports).
open_kdrv_venc keeps it for /proc and uses its own per-channel memory.

### The report

85 words at 0xD14, NA51103's order (word indexes):

| Word | Content |
|---|---|
| 0 | cycles (time = cycles / clock MHz) |
| 10 | row RC bits |
| 14..17 | row RC frame cost / complexity (LSB, MSB) |
| 21 | row RC reference coefficients (two halves) |
| 5 | scene change report: [31:16] blocks with motion (motion ratio = 100 * that / MBs, from the second picture) |
| 6 | bitstream length, bytes, headers included |
| 7 | bitstream checksum |
| 11, 12 | RDO cost |
| 20 | QP sum: over the 16x16 blocks (H.264), over the 64x64 CTBs (H.265); average = (sum + n/2) / n |
| 23 | AQ activity sum (Aslog2, averaged like the QP) |
| 24..29 | PSNR Y, U, V (LSB, MSB) |
| 53, 54 | rec CRC hits Y, C |
| 59..68 | block statistics: inter, skip, merge, intra 4/8/16/32, CU 64/32/16 |

(Against NA51089's `H26XREPORT` the words from about 13 on are shifted:
QP sum 20 instead of 19, the statistics 59 instead of 42.)

### Memory

The vendor takes each of a channel's reference frame buffers (one; two
or three with SVC / long-term, `h26xenc_start_job`) from the reference
pool libhdal fills (`VDOENC_SET_REF_BUF`): the first free buffer, in list
order (`allocate_buffer_from_mem_pool`), of at least
`h264/h265Enc_queryPaMemSize(1, height, width, height)` bytes (rotated:
(1, width, height, width)); with TMNR on, its TMNR buffer the same way,
`h26xEnc_queryTmnrPaBufSize(codec, w, h, ref_cmpr, gray)` bytes (motion
flags + luma, 3/4 of a line with reference compression, + chroma unless
gray; compression on by default). libhdal sizes the pool so: the
AHB80N04R-MH-V3 App 4 x 4055040 + 4 x 2949120 (1080p H.265 main frame /
TMNR), 4 x 671744 + 4 x 565248, 2 x 1622016 + 1179648; the
AHB80N16T-LM-V2 Sofia 16 x 1662976 + 16 x 1269760 (960x1080 main),
35 x 647168. open_kdrv_venc takes them at SET_INIT / TMNR set-up rather
than at the first job, so it takes the smallest free buffer that fits,
which lands each in the class libhdal meant whatever the order. When
no free buffer fits, the vendor's allocator makes a second pass: every
buffer in use that fits and is larger than the size its user took it
for (pool entry +28) has its user, if idle (`h26xenc_force_release_buffer`
refuses a channel with a job on the engine), give all its references
back (`h26xenc_set_release_ref_flag`: its next `h26xenc_start_job` takes
new ones, an IDR), then it looks again. open_kdrv_venc does the same one
channel at a time, the one wasting most first, and only for a channel
that took its buffer for less than the request (two 1080p mains, each
2366464 bytes of TMNR in 2949120-byte slots, would otherwise take one
slot from each other with every picture). `h26xenc_stop` gives a
channel's references back as well (VDOENC_SET_STOP). Its channel buffers (headers,
lists, H.265 aux, row RC, ...) come from memory it maps at load
(`h26xenc_init_buffer`) or its info pool. The sizes, with c = ceil(w /
64), mbr = ceil(h / 16), r = ceil(h / 64), A(x, a) = x rounded up to a:

    H.264 (getPaMemSize(full, lofs, w, h), +64 by the query):
      full: l = max(A(lofs, 16), h), frame = l * A(w, 64),
            side = mbr * A(4c, 8)
      else: l = max(A(lofs, 16), w), frame = l * A(h, 16), side = 0
      size = ((mbr * c * 64 + 0x11F + side + frame * 3/2) & ~31) + 64
    H.265 (lofs rounded to 64 by the query):
      full: l = max(A(lofs, 64), h), frame = l * A(w, 64),
            side = r * A(8c, 32)
      else: l = max(A(lofs, 64), w), frame = l * A(h, 64), side = 0
      size = ((r * c * 256 + 0x11F + tiles + side + frame * 3/2) & ~31) + 64

Over 2176 pixels wide without a tile mode H.265 is two tile columns
(`set_tile_config`: the first (w/2 + 127) & ~127 wide): `tiles` =
A(h >> 6, 64) * 0xA0 + ((h + 63) * 0x80 & ~0x1FFF) * 3/2, and `side` the
two columns' each twice. VDOENC_GET_MEM_SIZE (`h26xenc_get_mem_size`)
answers max(H.264(0, w, w, h), H.265(1, w, w, h, tile_mode_en)) -- one
frame buffer, which at 960x1080 (1,632,320) is less than a reference
needs (H.264 1,636,672, H.265 1,634,496). NA51068's: see
[../../na51068/docs/h26x-enc68.md](../../na51068/docs/h26x-enc68.md).

The AHB80N16T-LM-V2's Sofia sizes its pool buffers itself: 1,662,976
bytes for a 960x1080 main stream, 647,168 for a 704x576 sub stream (and
TMNR buffers of 1,269,760 / 503,808), each just over the vendor's
reference.

open_kdrv_venc's layout: a block a frame buffer -- Y A(w, 64) x rows
(H.264 rows rounded to 16, H.265 to 64), C half of it, its side info
(H.264 mbr * A(4c, 8); H.265 A(8c, 32) * r) and co-located MVs (H.264 codes
with the first block's) -- then the channel's own: the H.265 0x054
buffer and the RRC ping-pong pairs. A block is never larger than the
vendor's reference (host test, both chips, the resolutions the apps use),
so a channel takes, as the vendor, a pool buffer of at least the vendor's
size for each block, and its own buffers (tens of KB) as driver memory;
without pool buffers everything is one allocation; with a caller buffer
(`buf_addr`) the blocks go there. VDOENC_GET_MEM_SIZE gives the vendor's
answer times the frame buffers, or the blocks' size where that is larger
(the vendor's quirk above).

## Module parameters (vendor names and defaults)

| Parameter | Default | Meaning |
|---|---|---|
| `h26x_enc_max_width` / `h26x_enc_max_height` | 1920 / 1088 | largest picture (Load_NT98332: 2560x1440) |
| `max_total_cam_ch` | 8 | channels (NBD: 25) |
| `h26x_enc_max_chn` | 12 | channels per chip in the vendor's tables |
| `h26x_enc_max_chip` | 1 | |
| `h26x_enc_link_list` | 1 | link-list mode |
| `h26xenc_max_ll_num` | 2 | jobs a list |
| `h26x_enc_set_info_pool` | 1 | info buffer pool (NBD: 0) |
| `h26x_enc_auto_sleep_sram` | 1 | SRAM sleep |
| `h26x_enc_auto_gating_clock` | 1 | clock gating between jobs |
| `h26xe_clk` | 0 | clock rate, MHz, or Hz when above 100000 (the boards' load scripts: `380000000`); 0: from the device tree |

## /proc/kdrv_venc

`info`, `dbglevel`, `utilization`, `job`, `chn_info`, `mem_pool`, `engine`,
`gating_en`, `show_param`, `enc_param`, `tmnr`, `dbg`, `buf`, `ref`, `ll`,
and `param/` with `rdo264 rdo265 fro264 fro265 var lpm264 lpm265 rowrc aq
rnd scd motion_aq qp265 jnd bgr gdr osg_rgb mask_param` (the parameter
tables above; `echo <name> <value>`, `echo A <chn>` applies).

## The qemu model

qemu-bench's `nvt-media.c` ("NA51103 / NA51090's H.26x encoder") models
the control registers, link lists, BSDMA and report as above, with two
differences from the vendor driver: it puts the QP sum at report word 19
(the vendor reads 20) and the bits at 10; open_kdrv_venc falls back to
the QP it programmed when word 20 is 0. A compressed source (FUNC_CFG0
bits 2 / 3) is read as the plain picture it stands for, the way the
model's capture writes its SCE outputs: lines of 4/3 of the line offset
(rounded down to 32: 960 pixels for 720), the chroma as many of those
lines down as SRC_C is compressed lines after SRC_Y. It takes FUNC_CFG0 bit 17 as
"swap Cb and Cr" of an NV12 source, while the vendor sets that bit by
default; this only matters to the model's x264/x265 path. Pictures that
refer to other than the picture before (temporal layers, long-term
references) are coded against the picture in the frame buffer REF_Y
names (PIC_CFG bit 4 off: nothing refers to the picture) -- on an
encoder rebuilt at it, or intra on a fresh one that then holds it; H.265
in slices of a CTB row is coded in x265's own slices, inter (without
deblocking and SAO), in slices of several rows slice by slice, intra (a
last slice shorter than a CTB then a filler); other slice layouts are a
filler. Without x264/x265 the model writes the driver's headers and a
filler NAL as the slice.
