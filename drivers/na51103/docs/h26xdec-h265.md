# NA51103 H.265 decoder: per-picture register image

What open_h26xdec's H.265 path is written from (see also
[h26xdec.md](h26xdec.md) for the window, the link-list format and
H.264). A description of what the vendor NT98332 `h26xdec.ko` programs,
read from the binary. Field names come from the NA51068 SDK GPL headers
(`hevc_resmgr.h` `ST_HEVC_REG`, `hevc_hw.h`, `imvq.h`, `vps_hevc.h`).
Function names are the vendor module's symbols. "UNKNOWN" means not
determinable from the binary; section 7 lists what open_h26xdec does
about each.

Default module parameters (from `.data`/`.bss`), which select the code
paths described here:

| Parameter | Default | Effect |
|---|---|---|
| `h265_fifo_mode` | 0 | 0 = the mode described below (AD and BIN of one picture in one job). Non-zero = "FIFO" mode, only noted in passing. |
| `h265_only_support_single_slice_flag` | 1 | software parser stops after the first slice (see §5) |
| `h265_max_support_vps/sps/pps` | 2 / 2 / 2 | parameter-set id limits |
| `h265_max_support_st` | 13 | short-term RPS limit |
| `hw_timeout_delay` | 0x393870 | non-zero → hardware watchdog programmed |
| `real_pclk_rate` | 150 000 000 | used in the watchdog value |

## 0. How the vendor's structures map (needed to read the rest)

- The SDK headers do not match NA51103 byte for byte. Measured
  differences (from the field uses in `updateRegisterMapForParser`,
  `insertSliceIntoPicture`, `parseSPS`, `parsePPS`):
  - `ST_SPS` (0x7c4 bytes on NA51103): every field after the header is at
    the SDK offset − 8 (`chroma_format_idc` 0x1c, width 0x24, height 0x28,
    `bit_depth_luma_minus8` 0x34, `log2_max_pic_order_cnt_lsb_minus4` 0x3c,
    `log2_min_luma_coding_block_size_minus3` 0x78, ...,
    `scaling_list_enable_flag` 0x90, `scaling_list_data` 0x94, `amp` 0x6f4,
    `sao` 0x6f5, `pcm_enabled` 0x6f6, `num_short_term_ref_pic_sets` 0x708,
    `long_term_ref_pics_present` 0x70c, `num_long_term_ref_pics_sps` 0x710,
    `sps_temporal_mvp` 0x7b4, `strong_intra_smoothing` 0x7b5). PTL
    `general_profile_idc` is the byte at 0x0b.
  - `ST_PPS` (0x77c bytes): fields up to `num_tile_rows_minus1` at SDK − 8
    (0x0c `dependent_slice_segments_enabled` … 0x34 `tiles_enabled`,
    0x35 `entropy_coding_sync_enabled`, 0x38/0x3c tile cols/rows minus1).
    `MaxTileCols` = 20 and `MaxTileRows` = 22 on NA51103 (the parser
    refuses `num_tile_columns_minus1 > 19`, `num_tile_rows_minus1 > 21`),
    so `column_width[20]` at 0x42, `row_height[22]` at 0x6a, deblocking
    flags at 0x96..0xa0, `pps_scaling_list_data_present` 0xa4,
    `scaling_list_data` 0xa8, `lists_modification_present` 0x708,
    `log2_parallel_merge_level_minus2` 0x70c,
    `slice_segment_header_extension_present` 0x710, then a vendor word
    0x714 (DMA option bits, §1.4), `ctbSizeY` 0x718, `PicWidthInCtbsY`
    0x71c, `PicHeightInCtbsY` 0x720, `colBd[21]` 0x724, `rowBd[23]` 0x74e.
  - `ST_SLICE` (0x2f0 bytes copied): SDK offset − 8 (`sliceStartAddr` 4,
    `first_slice_segment_in_pic_flag` 0x15, `slice_pic_parameter_set_id`
    0x17, `slice_segment_address` 0x18, `PicOrderCntVal` 0x28,
    `short_term_ref_pic_set` 0x2c (`NumNegativePics` 0x2c,
    `NumPositivePics` 0x30, `UsedByCurrPicS0` 0xb8, `S1` 0xc8,
    `curr_num_delta_pocs` 0xd8), `num_long_term_sps` 0xdc,
    `num_long_term_ref_pics` 0xe0 (total LT entries), `UsedByCurrPicLt`
    0x168).
  - Picture resource: there is one (`MAX_PIC_RESOURCE_SIZE` 1), embedded in
    the context; its register image starts at picture + 0x5a0, so image
    word `R` (the offset `0xRRR` in `ST_HEVC_REG`) is picture + 0x5a0 + R.
    `triggerHW` passes picture + 0x5a0 to `setLLCMD` for both stages:
    **AD and BIN share one image per picture**. AD's words are captured
    when the AD part of the list is emitted; `updateRegisterMapForBin_post`
    then rewrites some words before the BIN part is emitted.
- NA51103 extends `ST_HEVC_REG` past the SDK's `reg204`: the BIN list
  writes `0x208`, `0x20c`, `0x210` (tile-boundary high bits, §1.3).
- `REGISTER2` words mean different things per stage (SDK): `0x08c` AD
  `wd_load` / BIN `poc`; `0x0e0` AD `bin_buf_size` / BIN `wd_load`;
  `0x104` AD `bin_dma_cmd_addr` / BIN `mv_pred_err_res_best_ref_addr_y`;
  `0x108` AD reserved / BIN best ref UV; `0x114` AD/BIN error-control
  layouts; `0x124`/`0x128`/`0x12c`, `0x130` likewise (see tables).

## 1. The image words

`setLLCMD(type 2 = AD)` emits `0x2004..0x2094`, `0x20cc..0x20e0`,
`0x20ec`, `0x20f4..0x20fc`, `0x2104`, `0x2108`, `0x2114`, `0x2120..0x212c`,
`0x213c..0x2144`. `setLLCMD(type 4 = BIN)` emits `0x2804..0x28c4`,
`0x28cc..0x28d4`, `0x28dc`, `0x28e0`, `0x28ec`, `0x28f0..0x28fc`,
`0x2904..0x2914`, `0x2920`, `0x2930..0x293c`, `0x2950`, `0x29d0..0x29e0`,
`0x29fc`, `0x2a00`, `0x2a08..0x2a10`.
Column "A/B": which stage list writes the word.

Sources: P = `updateRegisterMapForParser` (from SPS/PPS/first slice, once
per picture, called by `insertSliceIntoPicture`), A =
`updateRegisterMapForAd` (from `triggerEngine` before the AD part),
B = `updateRegisterMapForBin_post` (before the BIN part).

### 1.1 Sequence / picture parameter words (P)

| Reg | A/B | Bits ← source |
|---|---|---|
| `0x004` | A,B | [15:0] `pic_width_in_luma_samples`, [31:16] `pic_height_in_luma_samples` (SPS, not cropped) |
| `0x008` | A,B | [1:0] `chroma_format_idc` = constant 1; [2] `separate_colour_plane_flag` = 0; [3] `pcm_enabled_flag`; [7:4] `log2_max_pic_order_cnt_lsb_minus4`; [8] PPS `lists_modification_present_flag`; [15:12] `pcm_sample_bit_depth_luma_minus1`; [19:16] `pcm_sample_bit_depth_chroma_minus1`; [27:24] `pic_struct_uv/y` never set (0); [28] (`pic_ilf_first_wr_disable_flag`) set by B (§1.5); [31:29] 0 |
| `0x00c` | A,B | [2:0] `log2_min_luma_coding_block_size_minus3`; [6:4] log2 CTB size − 3 (min + diff); [10:8] `log2_min_transform_block_size_minus2`; [14:12] log2 max TB − 2 (min + diff); [18:16] `log2_min_pcm_luma_coding_block_size_minus3`; [22:20] log2 max PCM − 3 (min + diff); [26:24] `max_transform_hierarchy_depth_inter`; [30:28] `..._intra`; [31] `scaling_list_enable_flag` |
| `0x010` | A,B | [0] `amp_enabled_flag`; [1] `sample_adaptive_offset_enabled_flag`; [2] `pcm_loop_filter_disable_flag`; [3] `long_term_ref_pics_present_flag`; [4] `sps_temporal_mvp_enable_flag`; [5] PPS `sign_data_hiding_enabled_flag`; [6] PPS `cabac_init_present_flag`; [7] PPS `constrained_intra_pred_flag`; [11:8] `num_ref_idx_l0_default_active_minus1`; [15:12] `..._l1_...`; [22:16] `num_short_term_ref_pic_sets`; [29:24] `num_long_term_ref_pics_sps`; [30] (`hevc_enable_ad_bin_fifo`) = constant 1; [31] (`slice_nal_detect_ctrl`) = 0 in default mode (A and B both clear it; set only in FIFO mode without tiles) |
| `0x014` | A,B | [5:0] `init_qp_minus26` low 6 bits; [6] `transform_skip_enabled_flag`; [7] `cu_qp_delta_enabled_flag`; [10:8] `diff_cu_qp_delta_depth`; [11] `pps_slice_chroma_qp_offsets_present_flag`; [16:12] `pps_cb_qp_offset` (5-bit two's complement); [24:20] `pps_cr_qp_offset`; [25] bit 6 of `init_qp_minus26` (sign extension, `pic_init_qp_minus26_bit6`) |
| `0x018` | A,B | [0] `weighted_pred_flag`; [1] `weighted_bipred_flag`; [2] `output_flag_present_flag`; [3] `transquant_bypass_enabled_flag`; [4] `dependent_slice_segments_enabled_flag`; [5] `entropy_coding_sync_enabled_flag`; [6] `slice_segment_header_extension_present_flag`; [7] `tiles_enabled_flag`; [12:8] `num_tile_columns_minus1`; [21:16] `num_tile_rows_minus1` |
| `0x01c..0x044` | A,B | tile column boundaries, §1.3 |
| `0x048..0x084` | A,B | tile row boundaries low 8 bits, §1.3 |
| `0x088` | A,B | [0] `loop_filter_across_tiles_enabled_flag`; [1] `pps_loop_filter_across_slices_enabled_flag`; [2] `deblocking_filter_control_present_flag`; [3] `deblocking_filter_override_enabled_flag`; [4] `pps_deblocking_filter_disabled_flag`; [7:5] `log2_parallel_merge_level_minus2`; [11:8] `pps_beta_offset_div2` (4-bit); [15:12] `pps_tc_offset_div2` (4-bit) |
| `0x0d0` | A,B | [4:0] `len_slice_addr` = Ceil(Log2(PicSizeInCtbsY)) (PicSizeInCtbsY from SPS width/height and CTB size; 0 for one CTB); [9:5] first slice `NumNegativePics`; [14:10] `NumPositivePics`; [19:15] first slice `curr_num_delta_pocs` = NumDeltaPocs[RefRpsIdx] when the slice's own RPS uses inter-RPS prediction, else 0 (set in `parseSTRPS`); [25:20] `num_long_term_sps`; [31:26] total long-term entries (`num_long_term_sps + num_long_term_pics`) |
| `0x0d4` | A,B | [3:0] `len_list_entry` = Ceil(Log2(NumPicTotalCurr)) of the first slice (`getNumRpsCurrTempList`: count of used_by_curr S0 + S1 + LT); 0 when NumPicTotalCurr is 0 |
| `0x0f4` | A,B | `eced_max_ctb_nr` = PicSizeInCtbsY − 1 |
| `0x0f8` | A,B | constant `0x77f` (`sp_pos_sel_option`, `ilf_chroma_q_ofs_option`, `ira_hm91_en`, `ad_ver_ctl` = 0xf, `burst_pcm_en`, `slice_en`, bit 10 all set) |
| `0x0fc` | A,B | [4:0] `pps_cb_qp_offset`; [9:5] `pps_cr_qp_offset`; [10] `strong_intra_smoothing_enable_flag`; [13:11] `num_extra_slice_header_bits` |
| `0x090` | A,B | `slice_nr` [17:0]: P sets 0; A sets it to the number of slices the software parser inserted into the picture (1 with the default single-slice flag, §5) |
| `0x120` | A,B | the picture's output-format word (from `determineOutputSenario`): [1:0] `bit_depth_luma_minus8` (always 0, §5), [3:2] `mc_dma_mode_y` 0, [9:8] chroma bit depth 0, [11:10] `mc_dma_mode_uv` 0; [31] extra (reduced) write enable, [30:29] its ratio code (§4.3) |
| `0x138` | B | constant `0xffff` (`ec_lossy_mode_y` = `ec_lossy_mode_uv` = 0xff) |

Note: no slice-level syntax (slice type, slice QP, deblocking overrides,
SAO flags, ref-idx counts, entry points, weights) is ever programmed. The
hardware parses every slice header itself; software supplies only the bit
lengths it needs (`0x0d0`, `0x0d4`, `0x010` counts) and the reference
tables.

### 1.2 Buffers, sizes, controls

| Reg | A | B |
|---|---|---|
| `0x08c` | `wd_load` = context watchdog value (`H265Dec_SetHwTimeout`, §3.5) | `poc` = current PicOrderCntVal (32-bit) |
| `0x094` | `bs_cmd_addr` = bus address of the bitstream command table in the VPU work buffer (§2.1) | `bs_cmd_addr` = bus address of the **bin DMA command area** at the start of the CABAC buffer (§2.7); this is what the AD stage wrote via `0x104` |
| `0x098` | `rpic_addr` (§2.2) | same |
| `0x09c` | `rlist_addr` (§2.3) | same |
| `0x0a0` | — | `slc_len_addr`: never set, 0 |
| `0x0a4` | — | `mb_info_addr` = current frame's co-located MV buffer (§2.5) |
| `0x0a8` | — | `bin_uri_addr` = 0 (internal SRAM offset; `H265Dec_SetConfigSramBuf`) |
| `0x0ac` | — | `bin_col_addr`: never set, 0 |
| `0x0b0` | — | `ilf_upper_row_addr` = 0 (SRAM offset) |
| `0x0b4` | — | `ilf_tile_col_addr`: never set, 0 |
| `0x0b8` | — | `ilf_rec_y` = frame Y bus address |
| `0x0bc` | — | `ilf_rec_uv` = Y + (frame buffer size × 2 / 3) = Y + Y-plane size (§4) |
| `0x0c0` | — | `y_line_ofs` = `uv_line_ofs` = frame stride = 2 × align64(width) (§4) |
| `0x0c4` | — | `iqt_qs_addr` = scaling-list table (§2.4) |
| `0x0c8` | not written | not written (`frame_qp_addr` unused) |
| `0x0cc` | `dma_conf` = the image's previous value with bit 19 cleared (i.e. the previous picture's BIN value; 0 for the first picture after `H265Dec_Create` zeroes the context) | `dma_conf` = `0x31501` \| per-PPS bits (0x30, or 0x3c when any tile column is narrower than 6 CTBs; computed in `insertSliceIntoPicture`). `0x31501` = ILF burst, ILF URI local SRAM, ILF URI SI in SRAM, MISC URI local SRAM, RDMA preload, WDMA post-write; 0x30 = `PIPE_FLUSH_CNT(3)`; 0x0c adds `MISC_RD_AFTER_WR` and `PIPE_STALL_OPT`. Bit 19 (`LAST_CTB_IN_SLC_IN`) clear. Tile-column SRAM bits (9, 11, 13) clear. |
| `0x0d8` | `bin_out_addr` = CABAC data buffer bus address (§2.7) | not written by the BIN list (the image value is the same address) |
| `0x0dc` | `int_en` = `0x41` (finish + HW-timeout); FIFO mode without tiles: `0x40` | `int_en` = `0x41` |
| `0x0e0` | `bin_buf_size` = CABAC data buffer size (FIFO without tiles: `0xffffffff`) | `wd_load` = the same watchdog value as AD `0x08c` |
| `0x0ec` | `eced_max_dec_len` = the access unit's size in bytes as given by user space (`DecoderParams`+0x84, set in `H265Dec_SetBitstreamBuf`) | written by a *special write* from LL slot *s* = the value of AD's `0x20e4` (`bin_out_bit_len`) read back in the same list (§3.2). (FIFO mode with tiles also; plain FIFO writes `0xffffffff`.) |
| `0x0f0` | — | 0 (never set; `ilf_chk_sum` is read-only) |
| `0x104` | `bin_dma_cmd_addr` = bus address of the start of the user CABAC buffer, 64-aligned (§2.7) | best reference Y (error resilience): `rpic[best].Y`, where best = the DPB entry whose POC is nearest the current POC (`processDecodedPictureBuffer`); left unchanged if there is none |
| `0x108` | context field never written → 0 (reserved) | best reference UV `rpic[best].UV` |
| `0x10c` | — | [15:0] `rpic[best].POC`, [19:16] best index |
| `0x110` | — | `err_flag_addr`: never set, 0 |
| `0x114` | constant `0xfffff001` (`err_res_en` + all `err_detect_ad_en`) | same word (`0xfffff001`), interpreted with the BIN layout |
| `0x124` | `ctb_num_in_slc_addr` = 0 | not written |
| `0x128`/`0x12c` | tile row boundary bit 8 (§1.3) | not written |
| `0x130` | — | `ilf_upper_info_addr` = `0x19000` (SRAM offset) |
| `0x134` | — | `ilf_upper_si_addr` = `0x1b800` (SRAM offset) |
| `0x13c` | 0 | 0 |
| `0x140`/`0x144` | tile row boundary bit 9 (§1.3) | not written |
| `0x150` | — | `rpic_mcinfo_addr` (§2.6) |
| `0x1d0..0x1e0` | — | extra (reduced) write, §4.3 |
| `0x1fc`/`0x200` | — | tile row boundary bit 8 (§1.3) |
| `0x208` | — | tile column boundary bit 9 (§1.3) |
| `0x20c`/`0x210` | — | tile row boundary bit 9 (§1.3) |

### 1.3 Tile boundaries

Computed in `updateRegisterMapForParser` from the PPS `colBd[]`/`rowBd[]`
(cumulative CTB boundaries filled in `insertSliceIntoPicture`; uniform or
explicit spacing; entries past the last tile repeat PicWidthInCtbs /
PicHeightInCtbs). Units are 16 luma samples:
`x[i] = (colBd[min(i+1, 20)] × CtbSizeY) >> 4` for i = 0..31,
`y[i] = (rowBd[min(i+1, 22)] × CtbSizeY) >> 4` for i = 0..63. Without
tiles, `x[i]` = picture width in CTBs × CtbSizeY / 16 for every i, and the
same for `y`.

| Value | Where |
|---|---|
| `x[i]` bits [8:0] | `0x01c + 4·(i/3)`, field `i%3` at bit 0, 9, 18 (`0x044` holds i = 30, 31) |
| `x[i]` bit 9 | AD: bit 27 + `i%3` of the same word. BIN: `0x208` bit i (B clears bits 27–29 of `0x01c..0x044` first) |
| `y[i]` bits [7:0] | byte `i%4` of `0x048 + 4·(i/4)` |
| `y[i]` bit 8 | AD: `0x128` bit i (i < 32), `0x12c` bit i−32. BIN: `0x1fc` / `0x200` |
| `y[i]` bit 9 | AD: `0x140` bit i, `0x144` bit i−32. BIN: `0x20c` / `0x210` |

### 1.4 Constant-like fields summary

`0x0f8` = `0x77f`; `0x114` = `0xfffff001`; `0x138` = `0xffff`;
`0x010` bit 30 = 1; `0x008` [1:0] = 1; `0x0cc` (BIN) = `0x31501 | 0x30`
(| 0x0c for narrow columns); SRAM offsets `0x0a8` = 0, `0x0b0` = 0,
`0x130` = `0x19000`, `0x134` = `0x1b800`.

### 1.5 Other B-stage bits

- `0x008` bit 28 = (frame-ioctl field index 0x17 ≠ 0), stored by
  `H265Dec_SetRecBufferAddr` in the context (+0x1c78). Probably
  "do not write the primary reconstruction" (`b_drop_rec`), **UNKNOWN**.
  AD gets whatever the previous picture's B left in that bit.
- `0x1e0` bit 0 = frame-ioctl field 0x18 (+0x1c7c). Meaning **UNKNOWN**.

## 2. In-memory tables

### 2.1 Bitstream command table (`0x094`, AD)

Lives at the start of the per-channel VPU work buffer (`H265Dec_ReSetVpu`
zeroes the whole buffer and lays it out, all 64-byte aligned):

| Offset (from 64-aligned base) | Size | Content |
|---|---|---|
| 0 | 0x204 | bitstream command table |
| align64(0x204) | 1000 | scaling lists (`0x0c4`, §2.4) |
| align64(that + 1000) = R | 0x100 | reference picture table (`0x098`) |
| R + 0x100 | 0x140 | rpic MC info (`0x150`) |
| R + 0x240 | 0x18 | reference lists (`0x09c`) |

Table format (built by `updateRegisterMapForAd`), little-endian words:

| Word | |
|---|---|
| 0 | N = number of entries |
| 1 + 2k | bus address = S + k × 0x80000 |
| 2 + 2k | length = 0x80000 (every entry, including the last) |
| 1 + 2N, 2 + 2N | 0, 0 |

N = ceil(size / 0x80000), `size` = the access unit size from user space
(same value as AD `0x0ec`). S = the bus address recorded for the first
slice of the picture (`insertSliceIntoPicture`, from the parser: the
position of the slice NAL's start code minus 2 bytes; the scan path
additionally rounds it down to 4). The hardware therefore receives one
contiguous range starting just before the first slice's start code and
finds start codes and every later slice by itself; the end of data is
bounded by `eced_max_dec_len`. The exact meaning of the −2 adjustment is
**UNKNOWN** (it may be to include the leading zero of a 4-byte start code).

### 2.2 Reference picture table `rpic` (`0x098`)

16 entries × 16 bytes (`processDecodedPictureBuffer`):

| Byte | |
|---|---|
| 0 | POC & 0xffff (zero-extended 32-bit word) |
| 4 | co-located MV buffer (`mbInfoAddr`) of that frame |
| 8 | Y bus address |
| 12 | UV bus address (Y + frame size × 2/3) |

All 16 entries are first filled with the **current** picture (its POC,
MV buffer, Y, UV); then every frame in the vendor's DPB list (in list
order, at most 16) overwrites entries 0, 1, 2, …. Unused entries thus
point at the current picture.

### 2.3 Reference lists `rlist` (`0x09c`), 24 bytes

| Word | |
|---|---|
| 0 | L0 entries 0–7: rpic index of entry i in bits [4i+3:4i] |
| 1 | L0 entries 8–15 |
| 2, 3 | L1 likewise |
| 4 | long-term flags: bit i = L0[i] is long-term, bit 16+i = L1[i] |
| 5 | "POC ≤ current" flags: bit i for L0[i], bit 16+i for L1[i] |

Entry i of L0 is `RefPicListTemp0[i mod NumPicTotalCurr]`
(StCurrBefore, StCurrAfter, LtCurr) and of L1
`RefPicListTemp1[i mod NumPicTotalCurr]` (StCurrAfter, StCurrBefore,
LtCurr), all 16 slots filled. These are the **initial** lists:
`list_entry_lX` (`ref_pic_lists_modification`) is not applied in software
(it is only range-checked), consistent with the hardware parsing it
(`len_list_entry` in `0x0d4`). With NumPicTotalCurr = 0 (I pictures) all
nibbles and flags are 0. An index ≥ 16 is replaced by 0 (with a log).

### 2.4 Scaling lists `iqt_qs` (`0x0c4`), 1000 bytes

Written only when `scaling_list_enable_flag`; source = PPS list if
`pps_scaling_list_data_present_flag`, else SPS list, else defaults
(`processDefaultMatrix`, DC = 16). Byte layout:

| Offset | Content |
|---|---|
| 0 | sizeId 0 (4×4): 6 matrices × 16 bytes |
| 96 | sizeId 1 (8×8): 6 × 64 |
| 480 | sizeId 2 (16×16): 6 × 64 (the 8×8 base lists) |
| 864 | sizeId 3 (32×32): 2 × 64 |
| 992 | 16×16 DC values, 6 bytes |
| 998 | 32×32 DC values, 2 bytes |

Coefficients are copied in the order the parser stored them
(`ScalingList[sizeId][matrixId][]`); whether that is coded (up-right
diagonal) order or raster was not checked: **UNKNOWN**, check
`parseSLD`/`FUN_0002cf48` if needed. Without scaling lists the table is
not written (stays zero from `ReSetVpu`), `0x00c` bit 31 is 0.

### 2.5 Co-located MV buffer (`mb_info`, `0x0a4` and rpic word 1)

One per frame buffer, from user space (frame ioctl), 16-byte aligned.
Required size (`H265Dec_SetRecBufferAddr`): align64(W) × align64(H) / 16
bytes (16 bytes per 16×16 block). The current picture's goes in BIN
`0x0a4`; reference pictures' in `rpic` word 1. Content is produced and
consumed by the hardware: **UNKNOWN** format.

### 2.6 rpic MC info (`0x150`), 0x140 bytes

16 bytes per DPB entry in the same order as `rpic` (entries beyond the
DPB are not written): word 0 = that frame's stride in both halves
(`stride | stride << 16`), words 1–3 = 0.

### 2.7 CABAC buffer (`H265Dec_SetCabacBuffer`) and the AD→BIN hand-off

User space supplies one buffer (`VDODEC_IOCTL_SET_H265D_CABAC_BUF`). With
X = `(Hcfg >> 4) × 160 + 4` (Hcfg = a 16-bit value at
`DecoderParams`+0x7fe captured in `H265Dec_Create`, presumably the
configured maximum height: **UNKNOWN** exactly):

| Part | Address | Use |
|---|---|---|
| bin DMA command area | B0 = align64(buffer) | AD `0x104` (written by the AD hardware), BIN `0x094` (read by BIN as its bitstream command) |
| CABAC data | align128(B0 + X) | AD `0x0d8` (bin output), size AD `0x0e0` = buffer size − 2X (FIFO mode: − X) |

The second X is reserved and not used in default mode. The format of what
AD writes into the command area is **UNKNOWN** (hardware-generated).
Driver-side the only requirement is to pass the same B0 to AD `0x104` and
BIN `0x094`, and AD's `0x20e4` result to BIN `0x28ec`.

### 2.8 Not used in default mode

`slc_len` (`0x0a0`), `bin_col` (`0x0ac`), `ilf_tile_col` (`0x0b4`),
`frame_qp` (`0x0c8`), `err_flag` (`0x110`), `ctb_num_in_slc` / `llc_info`
(`0x124`, set 0), the `0x128`/`0x12c` llc meanings: no buffers are
allocated for them; the words are 0 or carry tile bits (§1.3).
`ilf_upper_info`/`si` and `bin_uri`/`upper_row` are internal-SRAM offsets
(dma_conf bits 8, 10, 12).

## 3. The link list for one picture

### 3.1 Calls

`h26xd_start_job` → `H265Dec_ReSetVpu`, `H265Dec_SetCabacBuffer`,
`H265Dec_ScanFirstHeader`, `H265Dec_SetEXWrite`,
`H265Dec_SetRecBufferAddr`, `set_first_ll_header` (job id),
`H265Dec_OneFrameStart` (software-parse the access unit,
`insertSliceIntoPicture` → `updateRegisterMapForParser`),
`H265Dec_TriggerStart`: `try2triggerEngine(AD)` →
`processDecodedPictureBuffer` (rpic/rlist), `triggerEngine` →
`updateRegisterMapForAd` → `triggerHW` → `setLLCMD(AD)`; then
`assignPictureTo(BIN)`, `try2triggerEngine(BIN)` → `triggerEngine` →
`updateRegisterMapForBin_post` → `triggerHW` → `setLLCMD(BIN)`. Later
`h26xd_ll_fire`: `IMVQ_VDEC_SetLLstartAddr` (`0x302c |= 0xff00`,
`0x3004` = list), `H265Dec_TriggerBin` → `setBINTriggerLLCMD`,
`IMVQ_VDEC_ConnectLLJob(4)` (end header), `IMVQ_VDEC_TriggerLLfire`
(`0x3000 = 2`).

### 3.2 Commands, in order (default, `h265_fifo_mode` = 0)

1. `0x0000 = 0x300000` (VDEC1 `IMVQ_EN`: bit 20 HEVC BIN, bit 21 HEVC AD0).
   `0x200000` instead when the list continues after a job of another codec
   type (`get_ll_type_change_flag`).
2. `0x2000 = 0x01530000`: clear AD status (write-1-to-clear bits 16, 17,
   20, 22, 24).
3. AD image `0x2004..0x2144` (list in §1).
4. `0x2000 = 0xe`: AD start (`dec_st` | `bs_cmd_adr_valid` |
   `bin_adr_valid`).
5. Only when an earlier job is already in the same list buffer and the
   codec did not change: `0x2800 = 6` tagged with the *previous* job's id
   (`single_write_cmd_pre_job`) — this starts the previous picture's BIN
   in parallel with this AD. Not emitted for one picture per list.
6. Job header, "continue at the next command" (`job_header_cmd`, current
   job id). It separates AD from what follows; the read in 7 is only
   meaningful after AD has finished, so this header evidently waits for
   the stage started in this job (**inferred**, the wrapper's exact header
   semantics are UNKNOWN).
7. Special read (`0x6 << 28`): `0x20e4` (`bin_out_bit_len`) into wrapper
   slot *s* (value field = slot, 0..7).
8. BIN image `0x2804..0x2a10`, with `0x28ec` emitted as a special write
   (`0x2 << 28`): value taken from slot *s*.
9. `0x0020` and `0x001c` (VDEC1 `IMVQ_WRAP_1/0_MC_CACHE_IDX`) = cache-index
   word (§3.4); `0x0010`, `0x0014`, `0x0018` (`IMVQ_WRAP_0/1/2_OPTION`) =
   `0x3302f`; `0x0008`, `0x000c` (`IMVQ_WRAP_01/02_AXI`) = `0x01010101`.
   Software then toggles *s* (0 ↔ 1).
10. (at fire time) `0x2800 = 6`: BIN start (`dec_st` | `bs_cmd_adr_valid`).
11. End header (address `0xfffffff0`).

There is no leading job header in the H.265 path (the H.264 path has
one); whether the wrapper needs it when the list starts fresh is
**UNKNOWN** (open_h26xdec's H.264 lists start with one and work).

`0x1800` is not written by the default-mode H.265 list; `VPU_AcquireHW(1)`
(→ `imvq_clk_enable`) clears its bit 1 (H.264 enable) by CPU write and
sets `0x0000` bits 20/21, `0x003c = 0x7` (`0x17 & 0x707`). (Inferred from
the code path; the branch depends on a register-return value.)

**Answer to "one picture per list":** yes — in default mode the vendor's
list for a picture is exactly AD, header, read-back, BIN, BIN start, end.
A simple driver can do one picture per list sequentially this way. The
AD/BIN overlap only happens when several jobs are batched in one list
(step 5).

FIFO mode (`h265_fifo_mode` ≠ 0, not default): AD part starts with a
header and `0x1800 = 0`, `0x0000 = 0x300000`, `0x2800 = 0x01530000`;
BIN part starts with `0x1800 = 0`, `0x0000 = 0x100000`,
`0x2800 = 0x01530000`; AD and BIN are started (`0x2000 = 0xe`,
`0x2800 = 6`) back to back without the read-back (except with tiles,
where it behaves like default mode); bin buffer size `0xffffffff`,
`slice_nal_detect_ctrl` = 1.

### 3.3 Completion (`h26xd_int_handler` → `h26xd_int_process` →
`H265Dec_ReceiveIRQ` → `H265Dec_ISRHandler` → `doEngineIsr`)

- One interrupt per list (job); the LL wrapper's `0x3018`/`0x301c` say
  which job ended (`update_ll_finish_table`, `chk_ll_finish_job`,
  `IMVQ_VDEC_LLCheckFinalJob`: `0x301c == 0xfffffff0`). Whether AD's own
  finish (with `0x20dc = 0x41`) also raises the CPU interrupt mid-list is
  **UNKNOWN**; the vendor handles AD and BIN status together in one pass.
- Before handling, `IMVQ_VDEC_CheckH264Enable`: if `0x1800` ≠ 0, reset
  the H.264 side (`0x1814 &= ~2`, `0x1000 |= 1` poll, poll `0x1824` bit 0,
  wrapper reset `0x1814 = 1` poll, `0x1814 |= 2`).
- `doEngineIsr`: `s_ad = 0x2000 & 0x01530000`, written back to `0x2000`;
  `s_bin = 0x2800 & 0x01530000`, written back to `0x2800`.
  AD: `s_ad` = 0 → nothing; bit 16 (picture finished) → OK; else bit 22
  → HW timeout; bit 20 (bin end/full) → error. Then
  (`check_hw_error`) `0x211c` ≠ 0 → error (logs `0x20e4` and `0x211c`).
  BIN: bit 16 → OK; else bit 22 → timeout; else error.
  Then `0x20dc = 0` and `0x28dc = 0` (interrupt enables off).
- After every H.265 job `VPU_ResetHW(1)`: `0x2000 |= 1` and `0x2800 |= 1`
  (soft reset, poll bit 0 clear), poll `0x0058 & 3 == 0`, write
  `0x2000`/`0x2800` back to themselves (clear status), `0x0000 &=
  ~0x300000`, `0x1814 = 1` (wrapper reset, poll), `0x0004 |= 0x220222`
  (`IMVQ_VDEC_EnableWrap`). On error `H265Dec_TriggerHandler` drops the
  frame.
- Status bits (`hevc_hw.h`): 16 picture finished, 17 BSDMA end, 20 BIN
  end, 22 HW timeout, 24 BIN full.

### 3.4 VDEC1 (common block) registers touched

| Reg | Name (`imvq.h` VDEC1) | Value |
|---|---|---|
| `0x0000` | `IMVQ_EN` | bit 20 HEVC BIN, bit 21 HEVC AD0 |
| `0x0004` | `IMVQ_AXI_WRAP_CTRL` | reset `0x10111` (poll clear), enable `\|= 0x220222`, disable `&= 0xffddfddd` |
| `0x0008` / `0x000c` | `IMVQ_WRAP_01_AXI` / `_02_AXI` | `0x01010101` |
| `0x0010..0x0018` | `IMVQ_WRAP_0/1/2_OPTION` | `0x3302f` (write merge, burst, MC cache, local SRAM, wait last write, cache-index update, merge ping-pong, 1-way x/y); bit 8 (10-bit) and 9 (compression) clear |
| `0x001c` / `0x0020` | `IMVQ_WRAP_0/1_MC_CACHE_IDX` | see below |
| `0x0034` / `0x003c` | interrupt status / mask | mask `0x7` |
| `0x0058` | busy | bits 1:0 |
| `0x0080` | — | `\|= 0x300000` once at setup (`IMVQ_VDEC_SetupRegisterBaseAddress`, which also sets `0x186c \|= 2`) |

Cache-index word (`triggerHW`, same value to `0x001c` and `0x0020`,
computed from the rlist nibbles of §2.3, L0 = words 0–1, L1 = words 2–3):

- a = L0[0].
- b: scan L0[1..15]; b = the first entry ≠ a (L0[15] if none, i.e. a).
- c: starts as a; for each later L0 index (after the one that gave b),
  stop as soon as c ∉ {a, b}, otherwise c = that entry.
- d: starts as b; while d = a, d = the next L1 entry (L1[1..15]).
- e: starts as L1[0]; once d ≠ a, for each later L1 index stop as soon as
  e ∉ {a, d}, otherwise e = that entry.

Word = `a | d << 4 | a << 8 | b << 12 | (log2CtbSize − 4) << 16 |
e << 20 | c << 24` ([17:16] = 0 for 16×16, 1 for 32×32, 2 for 64×64
CTBs; the SDK names [3:0]/[7:4]/[11:8]/[15:12] L0/L1 index hints,
[23:20] "additional different dpb index", [27:24] L0 index 2). For I
pictures all nibbles are 0. These are MC-cache hints; whether wrong
values only cost performance is **UNKNOWN**.

### 3.5 Watchdog value (`H265Dec_SetHwTimeout`)

`hw_timeout_delay × k + extra`, with k = 1, or about
align64(W)·align64(H) / 2^21 when that area exceeds 0x1fdfff, and extra =
(pclk / 200) × (AU size / 102400) when the AU size ≥ 0x19000, else 0.
Written to AD `0x08c` and BIN `0x0e0`. 0 when `hw_timeout_delay` = 0.

## 4. Output picture

### 4.1 Main output

- Frame buffer from user space; checked size ≥ align64(W) × align64(H) ×
  3/2 (`H265Dec_SetRecBufferAddr`), Y address aligned to 16
  (`alloc_frame_in_pool`).
- Y plane at the buffer start, Y size = align64(W) × align64(H).
- UV (interleaved) plane at Y + Y size (= Y + frame size × 2/3).
- Line offset written to the hardware (`0x0c0`, both halves):
  **2 × align64(W)**. Twice the width: the vendor's format is
  `KDRV_BUFTYPE_YUV420_16x2` / `HEVC_OUTPUT0_FORMAT_16x2_TRUE8`, a
  16-pixel × 2-row tiled layout where one "line" is a pair of picture
  rows. The exact byte order inside a 16×2 tile is **UNKNOWN** from this
  binary (the kernel never converts it).
- `pic_struct_y`/`pic_struct_uv` (`0x008` [27:24]) and `mc_dma_mode`
  (`0x120`) are always 0. Whether another value gives a raster
  (semi-planar) main output is **UNKNOWN**; the vendor never uses one.
- Who reads the tiles: not the kernel drivers (`h26xdec.ko` and
  `kflow_videodec` never convert or dump them; the LCD300, OSG, encoders
  and JPEG take no such format) but the VPE: `kflow_vpe` turns buffer
  type 0x13 into kdrv_vpe's "420HEVC", hardware source format 7 in VPE
  `0x008` [12:10] (`vpe_drv_uti_fmt_conv2_src_fmt`). It gets the base,
  the background size (`kflow_videodec` refuses H.265 whose size is not
  64-aligned; kdrv_vpe's source alignment table wants a height that is a
  multiple of 4 for this format, 2 for NV12) and crops at even x / y,
  and computes the addresses itself; no software does tile arithmetic.
  NA51068's VPE321 has the same source type (6). So the byte order
  inside a tile is not in any driver: **UNKNOWN**.
- qemu-bench's `nvt-h26xdec` writes 16×2 tiles at `0x28b8`/`0x28bc` with
  the line offset of `0x0c0` (by default; `hevc-16x2=off` raster), 16
  bytes of the upper row then 16 of the lower in each 32-byte tile, and
  its VPE model reads format 7 the same way.

### 4.2 Bit depth

8-bit only (§5). `0x120` [1:0]/[9:8] = 0.

### 4.3 Extra write (reduced copy), `0x1d0..0x1e0` (B)

Enabled when the channel's `sub_yuv_en` is set and W > `yuv_width_thrd`
(`H265Dec_SetEXWrite`, `determineOutputSenario`). Ratio code (format word
bits 30:29, from `sub_yuv_ratio`): 0 = 1/4 (ratio 4), 1 = 1/2 (2), 2 = 5/8
(0x20), 3 = 3/4 (0x40). No 1:1.

- Scaled size: W' = alignC(W) × ratio, H' = alignC(H) × ratio, alignC =
  round up to the CTB size; stride = align16(W') or, compressed,
  align16(align32(W') × 3/4); H' rounded up to 2. Buffer ≥ stride × H' ×
  3/2 (`alloc_frame_in_pool`, `H265Dec_SetRecBufferAddr`).
- `0x1d0`: bit 0 = 1; bits [11:8] = ratio code when 1..3, else 0; bit 12
  = compressed (frame-ioctl field 0x1a ≠ 0); bit 4 = (`0x1e0` bit 0) XOR
  (frame-ioctl field 0x19 ≠ 0) (meaning **UNKNOWN**). Whole word 0 when
  not enabled (then `0x1d4..0x1dc` keep stale values).
- `0x1d4` Y = second buffer address (16-aligned); `0x1d8` UV = Y + size
  × 2/3; `0x1dc` = stride | stride << 16.
- The stride being W' (not 2 × W') suggests the reduced copy is raster
  semi-planar, unlike the main output: **inferred, unverified**.

## 5. Features and limits

| Feature | Vendor |
|---|---|
| Profile | `H265Dec_ScanFirstHeader` refuses `general_profile_idc` ≠ 1 (Main only) |
| Bit depth | refuses `bit_depth_luma_minus8` ≠ 0 or `bit_depth_chroma_minus8` ≠ 0; `determineOutputSenario` also fails the frame for non-zero depths. 8-bit only. |
| Chroma format | parser accepts up to 3, but `0x008` hard-codes 4:2:0 |
| Size | SPS width/height ≤ `h26xd_max_width/height`; hardware capability 4096 (SDK) |
| Parameter sets | ids limited by `h265_max_support_vps/sps/pps` (default 2); short-term RPS by `h265_max_support_st` (13) |
| Tiles | parsed, boundaries programmed (≤ 20 columns, ≤ 22 rows); refused when no HDAL CABAC buffer (`h265d_hdal_allocate_buffer_flag` 0). No DRAM tile-column buffers (`0x0ac`, `0x0b4` = 0) and the tile-column SRAM bits of `dma_conf` are clear, so multi-column tiles may not work: **UNKNOWN** |
| WPP (`entropy_coding_sync`) | flag passed in `0x018` bit 5; no other handling. Works or not: **UNKNOWN** |
| Dependent slices | flag in `0x018` bit 4; hardware parses. **UNKNOWN** if tested |
| Multiple slices | hardware parses all slices from the single bitstream range. With the default `h265_only_support_single_slice_flag` = 1 and `lists_modification_present_flag` = 0 the software parser reads only the first slice and treats the picture as complete (`H265Dec_OneFrameStart`), so `slice_nr` (`0x090`) = 1 even for multi-slice pictures; with lists modification present it parses the whole AU (`H265Dec_ScanFirstHeader` restores the full size). Whether `slice_nr` must be exact: **UNKNOWN** |
| PCM | supported (fields in `0x008`, `0x00c`, `0x010`) |
| Scaling lists | supported (§2.4) |
| Long-term refs | supported in the RPS/DPB code and `rlist` flags; `lt_ref_pic_poc_lsb_sps` is not passed to the hardware |
| Weighted prediction | flags only; tables parsed by the hardware |
| Reference count | 16 rpic entries, 16 list entries per list |
| Bitstream | one AU per job; 512 KiB chunks in the command table |

## 6. Open points

- Wrapper job-header semantics between AD and BIN (wait or not).
- 16×2 tile byte layout; raster output option.
- Content/format of the AD→BIN bin DMA command area and of the
  co-located MV buffers (hardware-internal; only sizes are known).
- Order of scaling-list coefficients.
- Meaning of frame-ioctl fields 0x17–0x19 (`0x008` bit 28, `0x1e0` bit 0,
  `0x1d0` bit 4).
- Whether AD's finish interrupt reaches the CPU mid-list.

## 7. In open_h26xdec

Implemented as above, one picture per list in the default mode (AD, job
header, `0x20e4` read-back, BIN, start, end), with these choices:

| Point | open_h26xdec |
|---|---|
| list start | no leading job header, as the vendor's H.265 path |
| bitstream table | the vendor's form: entries of 0x80000 from the first slice's start code (offset rounded down to 4); a wrapped ring buffer gets two entries with their real lengths (**unverified**) |
| `0x0cc` (AD) | the previous picture's BIN value with bit 19 clear, 0 at first |
| watchdog (`0x08c` AD, `0x0e0` BIN) | the vendor's value (§3.5, `hw_timeout_delay` 3750000 at `real_pclk_rate` 150 MHz); an AD timeout (bit 22) ends the job at once, BIN never running |
| best-reference words (`0x104`..`0x10c` BIN) | the reference with the nearest POC |
| `0x008` bit 28, `0x1e0`, `0x1d0` bit 4 | 0 |
| CABAC buffer split | X from the picture's 64-aligned height (the vendor's configured height is UNKNOWN) |
| scaling lists | coded (up-right diagonal) order, **unverified** |
| reference lists | the initial lists repeated over 16 slots, as the vendor; modifications left to the hardware |
| completion | the interrupt handler takes `0x2000`/`0x2800` status (`& 0x01530000`), written back; success = BIN bit 16, no other AD/BIN bit, `0x211c` 0; afterwards the stage resets of 3.3 |
| codec switch | before the first H.265 picture after an H.264 one (and the first since probe), CPU writes as the vendor's `IMVQ_VDEC_CheckH264Enable` / `VPU_AcquireHW(1)`: `0x1814 &= ~2`, `0x1000 \|= 1` (poll), `0x1814 = 1` (poll), `0x1800 &= ~2`, `0x0004 \|= 0x220222`. Without it `0x1800` stays `2` from the H.264 list and every H.265 picture ends AD done, BIN watchdog (`0x2800` bit 22) until a reboot (seen on an NT98332). Nothing while the codec stays the same |
| output | Y at the buffer start, UV at Y + align64(W) x align64(H), line offset 2 x align64(W) (16x2 tiles, `dst_fmt` `KDRV_BUFTYPE_YUV420_16x2`) |
| output order | pictures are bumped (C.5.2) with `sps_max_num_reorder_pics`; `pic_output_flag` 0 pictures are decoded and their job fails |
| refused | not 4:2:0 8-bit, pictures before the first IRAP, RASL pictures of a CRA that starts the stream |

Unconfirmed on hardware: everything. qemu-bench decodes the access unit
with libavcodec, writing 16x2 tiles, and checks the image words of §1.1,
the tile boundaries, the POC, `rpic` / `rlist` (§2.2, §2.3) and the
scaling table (§2.4, coded order) against the access unit; a job whose
image the bitstream contradicts fails (`0x211c` non-zero).
