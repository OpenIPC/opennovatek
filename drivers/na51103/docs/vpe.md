# VPE: the NA51103 scaler (kdrv_vpe, kflow_vpe)

The VPE (video process engine, `vpe@f0410000`, `"nvt,vpe"`, SPI 3, clock
`f0410000.vpe`) scales, crops, flips and rotates YUV pictures into windows
of other pictures, with optional sharpen, multi-resolution (MRNR) and
temporal (TMNR) noise reduction and privacy masks. The NVR (NBD80N32RA)
builds its live-view grid with it: every preview tile is a VPE job from a
decoder picture into a window of the LCD300's frame, and empty tiles are
"fill" jobs that paint a window with a background colour.

Two vendor modules drive it: `kdrv_vpe.ko` (1.00.02, the engine) and
`kflow_vpe.ko` (1.0.11.000, the em entity and `/dev/kflow_vpe`). The open
modules are [`open_kdrv_vpe.ko`](../kdrv_vpe/) and
[`open_kflow_vpe.ko`](../kflow_vpe/).

Sources of the facts below, marked in brackets:

- [bin] the vendor's NA51103 modules (AHB80N04R-MH-V3, 4.19.148), read
  with Ghidra; function names are the vendor's symbols;
- [qb] qemu-bench's VPE model (`hw/misc/nvt-engine.c`, `scaler=on`,
  `docs/novatek.md`), written from the same modules and the NVR's traces;
- [ns] the NS02501 SDK's GPL kdrv_vpe headers (`vpe_drv_ctl.h`,
  `vpe_eng_int_reg.h`): same driver family, newer VPE (with DCE, 36-bit
  addresses), different register map above 0x10; used for names;
- [68] the NA51068 SDK's GPL kflow headers (`vpe_ioctl.h`, IQ defaults).

## NBD vs AHB

`kflow_vpe.ko` of the NBD board differs from the AHB one only in the
build: the version string (1.0.11.000) and code are the same, the build
date is `Jan  3 2023 17:09:31` instead of `Aug  1 2023 14:29:13` and the
build id differs (36 bytes in all) [bin]. The difference that matters is
the NBD load script:

    insmod kflow_vpe.ko mod_init=1 max_chip_num=1 max_eng_num=2 max_minor_num=255 max_md_lv_num=16 max_total_cam_ch=32 sw_bal_mode=1

`max_eng_num=2` (two logical engines, both on the one hardware engine:
`vpe_drv_eng_get_eng_num()` is 1), 32 channels, and `max_md_lv_num`,
which neither build declares (the kernel ignores it with a warning). The
open module accepts and ignores it, so both scripts load it quietly.

## Registers

32-bit registers, 0x1040 bytes. Each `vpe_eng_set_*_buf_reg()` of the
vendor sets fields of a shadow copy and marks the word dirty; the dirty
words go into the job's link list [bin].

| Offset | Field | Source |
|---|---|---|
| 0x000 | CTRL: [0] reset, [30] start a single job, [31] fire the link list at 0x300; [29:24] kept by the driver | `vpe_eng_trig_ll_hw_reg`, `_single_` [bin], [ns] |
| 0x004 | [3] sharpen, [4] MRNR, [5] TMNR enable, [15:8] privacy mask enables | `vpe_eng_set_*_enable_buf_reg` [bin] |
| 0x008 | source: [0] TMNR ref write, [2] ref read, [5:4] rotation (0, 2 cw, 3 ccw), [6] ref decode, [7] ref encode, [12:10] format, [15:14] MRNR edge out, [17] sharpen tuning out, [18] motion map, [21:20] range conversion (0, 2 PC→TV, 3 TV→PC), [24] UV swap, [25] ref-read UV swap, [26] ref-write UV swap, [27] V flip, [28] H flip, [31:29] motion channel | `vpe_eng_set_src_*`, `_rot_dir_`, `_tmnr_*` [bin] |
| 0x010 | source size: [13:0] width (also the line offset), [29:16] height | `_global_src_size_` [bin] |
| 0x014, 0x018 | TMNR reference read / write size | [bin] |
| 0x01C | processed part: [13:0] height, [28:16] width | `_global_proc_size_` [bin]; [qb] reads it as the shown part |
| 0x020 | [12:0] processed y start; [28:16] TMNR ref-read y start | [bin] |
| 0x024 | TMNR ref-write y start | [bin] |
| 0x100..0x16C | MRNR: edge-detect thresholds, smoothing thresholds 0x140..0x14F (bytes), chroma 0x130/0x138 [25:16], strengths 0x168 ([3:0] Y1, [7:4] Y2, [23:20] C) | `vpe_eng_set_mrnr_*` [bin] |
| 0x170..0x23C | TMNR, see [TMNR](#tmnr) | `vpe_eng_set_tmnr_*` [bin] |
| 0x240..0x25C | sharpen: 0x240 [0] edge weight source, [15:8] threshold, [23:16] gain, [31:24] noise level; 0x244 edge strengths 1/2 and flat strength; 0x248 coring, blend, bright and dark halo clip; 0x24C..0x25C the 17-point noise curve | `vpe_eng_set_shp_*` [bin] |
| 0x260..0x27C | palette 0..7: [7:0] Y, [15:8] Cb, [23:16] Cr | `vpe_eng_set_palette_color_` [bin], [ns] |
| 0x300 / 0x304 | link list address, [3:0] of 0x304 bits 35:32 (written 0) | `vpe_eng_trig_ll_hw_reg` [bin] |
| 0x308 / 0x30C | source Y address / bits 35:32 (written 0; no UV address: UV follows Y at width × height) | `_dma_src_addr_` [bin] |
| 0x310 / 0x318 / 0x320 / 0x328 | TMNR reference read, reference write, motion read, motion write (+4: bits 35:32) | `_dma_tmnr_*` [bin] |
| 0x360 + 8 r | output r frame address (r = 0..3; +4 bits 35:32, written 0; UV follows Y) | `_res_x_dma_out_addr_` [bin] |
| 0x3C0 / 0x3C4 | pipe order (MRNR, TMNR, sharpen) | `_pipe1_`, `_pipe2_` [bin] |
| 0x400 | interrupt status, write 1 to clear: [0] frame end, [1] link-list error, [2] link list end, [3] DMA0 error, [4] DMA1 error | `vpe_eng_isr_hw_reg` [bin] |
| 0x404 | interrupt enable (same bits) | `vpe_eng_gen_int_en`: 1 for a single job, 4 for a list [bin] |
| 0x490.. | link-list status, 4 bits per job id (8 per word): [0] done, [3] error | `vpe_eng_get_llsts_hw_reg` [bin] |
| 0x500 + 0x80 r | output r (see below) | [bin] |
| 0x800 | column 0: [11:0] processed width, [28:16] x start | `_col_x_proc_hsize_` [bin] |
| 0x804 | column: [12:0] TMNR reference read x, [28:16] reference write x | `_col_x_tmnr_ref*_xstart_` [bin] |
| 0x808 | column: TMNR reference write crop, [12:0] x, [27:16] width, [31] on | [bin] |
| 0x80C, 0x81C | column: motion-detection windows (not used) | [bin] |
| 0x818 | column: [12:0] its x in the processed part (the running sum of the columns' widths less their overlap; the vendor's debug print calls it "colx") | `_col_x_hsize_` [bin] |
| 0xA00..0xB1C | privacy mask, see [Privacy mask](#privacy-mask) | `vpe_eng_set_mask_*` [bin] |
| 0xB88..0xB98 | TMNR reference compression table (fixed) | `_tmnr_ycc_qtbl_` [bin] |

Formats (0x008 [12:10] for the source, 0x500 [13:11] for an output) from
the driver's format enum (`vpe_drv_uti_fmt_conv2_*`): source 4:2:2 0,
NV12 4, the decoder's compressed 4:2:0 ("SCE") 3, 16×2 tiles 7; output
4:2:2 0, NV12 2, SCE 3, Y-SCE 4, "420HEVC" 5 [bin].

### Output r block (0x500 + 0x80 r)

| Offset | Field |
|---|---|
| +0x00 | control: [0], [2], [3] set for a used output (the vendor sets these three, [1] clear; names unknown), [9:8] range conversion, [13:11] format, [15], [18:16] background palette index |
| +0x08 | [13:0] scaled height |
| +0x0C | frame size: [13:0] width (line offset), [29:16] height |
| +0x10 | window: [12:0] y, [29:16] height |
| +0x14 | result region: y, height (relative to the window) |
| +0x18 | hole (pip): y, height |
| +0x1C | scaler input crop: y, height |
| +0x20 | scaler algorithm selects: [1:0] Y luma, [3:2] X luma, [5:4] Y chroma, [7:6] X chroma, [8] |
| +0x24 | step: [15:0] horizontal, [31:16] vertical, 4.12 (0x1000 = 1:1) |
| +0x28 / +0x2C | horizontal / vertical averaging: [12:0] divisor, [23:16] tap mask |
| +0x30..+0x3C | low-pass coefficients, two 10-bit values a word (H at +0x30, V at +0x38) |
| +0x40 | "tc" crop: y, height |
| +0x50 | column 0: [11:0] scaled width |
| +0x54 | column 0 window: [12:0] x, [27:16] width |
| +0x58 / +0x5C / +0x60 / +0x64 | column 0 result, hole, scaler crop, tc crop ([10:0] x, [27:16] width; +0x64 [31]): the part of the result kept, the whole result in the vendor's lists (0: nothing is written on silicon) |
| +0x68 | column 0 [17:0] initial phase |

Scaling factors [bin, `vpe_eng_column_sca_config`]: step =
((n − 1) × 4096 + (m − 1) / 2) / (m − 1) for n source and m destination
pixels; the divisor is 4096 / ⌈step / 4096⌉ (0x1000, 0x800, 0x555, 0x400,
0x333, 0x2AB, 0x249, 0x200) and the tap mask comes from a step-range
table (0x08, 0x18, 0x38, 0x1C at 3.0, 0x3C, 0x7C, 0x3E at 5.0, 0x7E, 0xFE,
0x7F at 7.0, 0xFF).

### Columns

The engine processes at most 2048 source pixels of a line at a time
(`vpe_eng_column_chk`: a source wider than 0x800, or rotated with more
than 0x200 lines, needs columns; `vpe_eng_cal_src_in_stripe_v3` splits
into up to 32 with an overlap that grows with the downscaling ratio)
[bin]. The column registers (0x550..0x568 of each output, 0x800..0x81C)
describe one column; a job of n columns is n list segments, each writing
its column's registers, joined by "next" commands (the job id field of a
"next" is the column) [bin `vpe_drv_flow_proc`, `vpe_drv_sca_set_col`].
The registers before them (source, processed part — the whole crop,
"pre-scaler merge width" — steps, outputs) are written once, in the
first segment.

Flips and rotation [bin `vpe_eng_column_sca_config`, its switches on
the direction; `vpe_eng_get_in_column_info`]: the engine sees the whole
source turned and flipped, and the driver gives the crop, each output's
scaler crop and the columns in that picture. An H flip's crop x is W −
(x + w) (W the source width of 0x010, which stays the source's), a V
flip's y H − (y + h); a clockwise turn's crop is (H − (y + h), x, h, w),
a counter-clockwise one's (y, W − (x + w), h, w), the processed size
0x01C and its y 0x020 in the turned picture; an output's scaler crop is
moved the same way within the crop. The columns are then planned in that
frame, left to right, with nothing else mirrored: column 0's source x
(0x800) is the right end of the crop in memory for an H flip, and its
window part (+0x54) is the window's left end. A flipped job of several
columns is thus the mirror of the whole window. Rotation and flips
together are refused; turned, a column is at most 512 source lines
(the turned picture's width) and the vendor splits more into columns.

The open driver's split ([`vpe_col_plan()`](../kdrv_vpe/vpe_drv_logic.h),
its own, not the vendor's algorithm): the window of the job's single
output is cut into n parts of equal width (16-aligned, 32 for SCE
outputs; the last takes the rest); each part maps to source
[o0 × step, (o1 − 1) × step] and reads that plus a margin of 16 pixels per
unit of step (at most 48), 8-aligned, at most 2048. Per column:

| Register | Value |
|---|---|
| 0x800 | [11:0] the column's source width (with margins), [28:16] crop x (in the turned / flipped frame) + its source x |
| 0x818 | its source x in the crop |
| +0x60 (scaler crop) | [10:0] where the mapped part starts in the column, [27:16] its width |
| +0x50 | the part's width in the window |
| +0x54 | [12:0] window x + the part's x, [27:16] its width |
| +0x58 / +0x5C | the result region / hole cut to the part, x relative to it |
| +0x68 | [17:0] phase: the 4.12 position of the part's first pixel from the scaler crop start (< 0x1000) |
| 0x804 / 0x808 | TMNR: reference x (as the source), write x and crop (the column) |
| 0x320 / 0x328 | TMNR: motion buffer + column × ⌈height / 8⌉ × 32 |

A job of more than one column must have one output and no scaler crop;
turned, a column is at most 512 wide in the turned picture (512 source
lines). The open driver turns and flips the crop, the scaler crops and
the privacy masks' lines into the engine's frame as the vendor does
(`vpe_eng_rect()`, `vpe_eng_line()`: a mask stays on what it covers).

## Link list

The list is 64-bit commands in DDR, low word first [bin
`vpe_drv_ll_write_reg`, `_add_next_cmd`, `_fire_null_cmd`; qb]:

| hi | lo | |
|---|---|---|
| `0x8F000000 \| offset[12:0]` | value | register write ([27:24] byte enables, all four) |
| `0x20000000 \| next[39:24]` (hi[15:0]) | `next[23:0] << 8 \| id[3:0]` | continue at next (16-byte aligned) |
| `0` | `id[3:0]` | end of the list (job id) |

Sequence [bin `vpe_drv_flow_proc`, `vpe_eng_trig_ll_hw_reg`]: build the
list (the interrupt enable, 4, is one of its writes), write its address
to 0x300 and 0 to 0x304, then set CTRL bit 31 keeping bits 29:0. The list
end sets 0x400 bit 2; the handler writes the status back. The vendor puts
one job's columns into one list (a "next" between columns) and fires the
jobs of a group one after another.

### TMNR

Temporal noise reduction filters the source against a reference picture
of the same geometry, with a motion buffer of 32 bytes per 8 lines per
column that is read and written every job (one buffer for both, as
`VPE_IOC_SET_TMNR_MTN_BUF` sets it; the vendor refuses TMNR when it is
smaller than columns × ⌈height / 8⌉ × 32) [bin `vpe_drv_tmnr_proc`,
`vpe_drv_sca_set_col`].

| Offset | Field |
|---|---|
| 0x004 [5] | TMNR on |
| 0x008 | [0] write the reference (0x318), [2] read it (0x310), [6] / [7] reference decompress / compress (SCE sources), [18] motion map output, [31:29] its channel |
| 0x014 / 0x018 | reference read / write size: [13:0] width, [29:16] height (the crop) |
| 0x020 [28:16] | reference read y start (the crop's y); 0x024 [12:0] write y start (0) |
| 0x170 | [0] luma, [1] chroma on, [2] small vibration suppression, [3] / [4] zero centre weight 2D / 3D, [7:6] blur strength, [11:8] / [15:12] luma / chroma temporal suppression (`avoid_residue_th`), [23:16] block sample step (1), [31:24] maximum block edge variance (40) |
| 0x174 | motion level thresholds: Y k1, Y k2, C k1, C k2 (bytes) |
| 0x178 | [4] dithering, [6:5] Y, [9:8] U, [12:11] V bits |
| 0x17C | strengths: [7:0] Y 3D, [15:8] C 3D, [23:16] Y 2D, [31:24] C 2D |
| 0x180 + 8 i | luma noise model i (0..7): base \| std << 16; +4 coefa \| coefb << 16 |
| 0x1C0 + 4 i / 0x1E0 + 4 i | Cb / Cr model: mean \| std << 16 |
| 0x200, 0x20C, 0x218, 0x224, 0x230 | LUTs (4 bytes): Y 2D, Y 3D 1, Y 3D 2, C 2D, C 3D |
| 0x228, 0x22C / 0x23C | dithering seeds, luma / chroma (random per job) |
| 0x234 | [0] false colour suppression, [7:4] strength, [15:8] threshold |
| 0x238 | [0] the source is the reference, [2:1] output filter, [3] YCC mode (`err_compensate`) |
| 0xB88 | 0x75614E3A; 0xB8C..0xB98 the bytes 1, 3..16, 19 |

kflow [bin `vpe_tmnr_data_transform_process`, `tmnr_lock_refer_buffer`]:
the reference is the fd's previous source, kept with
`video_reserve_buffer(job, 0)` and released when the next job is done;
without one (first job, other geometry or format) the job filters against
itself (0x238 [0] = 1, output filter 3, strengths 0). A pattern job does
no TMNR. The open kflow does the same; the vendor's second mode (a
reference written by the engine into working buffers, refw) is not used.

### Privacy mask

Eight windows, each a convex quadrilateral given as four lines
a·x + b·y + c (source coordinates) [bin `vpe_drv_mask_proc`,
`vpe_eng_set_mask_*`; kflow `mask_corner_sorting`, `vpe_mask_set_win_info`]:

| Offset | Field |
|---|---|
| 0x004 [15:8] | window enables |
| 0xA00 | [23:16] mosaic block width, [31:24] height (`SET_MASK_MOSAIC_SIZE`) |
| 0xA08 + 0x24 k | window k: [1:0] mosaic, [6:4] palette entry, [9:8] area (0 inside, 1 outside, 2 line), [24:16] 256 − alpha |
| 0xA0C + 0x24 k + 8 j | line j (0..3): [15:0] a, [31:16] b (signed); +4 [29:0] c, [30] the area is outside |

kflow orders the four points around the leftmost one by the slope from
it (a vertical edge counting as ±10000), takes the lines between
consecutive points (a = y0 − y1, b = x1 − x0, c = x0·y1 − y0·x1) and
disables a window whose points do not make a convex quadrilateral. The
open module does the same, and for the decoder's reduced copy divides
the points by its ratio (the vendor scaled only c).

### Pattern images

`SET_PATTERN_IMAGE` stores up to five pictures (type, address, size);
`SET_PATTERN_SEL` selects one for an fd with a place in the frame in
percent (x, y, w, h; flush right/bottom when x + w or y + h is 100), an
optional crop of the picture and a background palette entry. While
selected, the fd's jobs scale the pattern instead of their source into
that place (at least 64×64) [bin `vpe_sca_set_pat_sel`, kflow helper of
`vpe_sca_data_transform_process`]. The open module does the same.

## Job flow (open modules)

    em (gs, or usr_proc's usr_trigger_vpe / usr_push_list_vpe)
      -> kflow_vpe putjob(root job)            [atomic context]
           properties + buffers -> struct vpe_drv_job_cfg per em job
      -> vpe_drv_ctl_put_job(head of n jobs)   [queued]
           per job: checks, registers, list, fire (CTRL[31])
      <- interrupt 0x400[2]: next job ... last job: head->callback
      <- kflow: job->status (FINISH/FAIL), root->callback(root)

A job kdrv refuses (bad geometry, alignment) completes with
`VPE_DRV_STS_ERROR`; a job without an interrupt within one second fails
and the engine goes on. Jobs that fail before reaching kdrv (bad
properties, queue full) are completed as failed from a work item, outside
em's putjob lock.

### em properties to the kdrv job

From `vpe_flow_to_vg_process` and `vpe_sca_set_to_drv` [bin]; values are
`hi << 16 | lo`.

| id | name | job field |
|---|---|---|
| 0x001 | `src_fmt` | [7:0] source type: 0x10 NV12, 0x11 SCE, 0x13 16×2, 0x20 4:2:2, 0 none (fill job); [15:8] the sub picture's type |
| 0x002, 0x003 | `src_xy`, `src_dim` | source crop (x, y, w, h) |
| 0x004 | `src_bg_dim` | source picture size (= line offset) |
| 0x005, 0x006 | `src_xy2`, `src_dim2` | second (pip) source: read, not used (see README) |
| 0x007 | `src_type` | 0 means UV swapped (usr_trigger_vpe `uv_swap`); em does not pass a decoder's on |
| 0x100 | `dst_fmt` | output format (or the output buffer's `btype`) |
| 0x101, 0x102 | `dst_xy`, `dst_dim` | window in the frame |
| 0x103 | `dst_bg_dim` | frame size |
| 0x104, 0x105 | `dst_xy2`, `dst_dim2` | second window: read, not used |
| 0x300 | `vpe_feat` | [3:0] drawing order (layer), [11:8] keep the aspect ratio (window shrunk, centred), [19:12] background palette index, [31:28] split mode (not used) |
| 0x301, 0x302 | `hole_xy`, `hole_dim` | hole (not written) inside the window |
| 0x403 | `flip_rot` | [7:4] flip (vpd: 1 V, 2 H, 3 both), [3:0] rotation (1 left, 2 right; 180 refused); not both |
| 0x500 | `sub_yuv` | use buffer 1, the decoder's reduced copy. em gives it, 0 or 1, to a decoder's pictures only: its plain (H.264) and compressed ones get the source UV swap (`0x008` [24]), the 16x2 ones do not (NT98332 board) |
| 0x512 | `yuv_range` | range conversion, unless the fd's `SCA_YUV_RANGE` is set |
| 0x513 | `sub_bg_dim` | the reduced copy's size |
| 0x517 | `sub_yuv_frac` | num << 16 \| den: the copy is num/den smaller (crop scaled with it) |

Buffers: `in_buf.buf[0]` the source, `in_buf.buf[1]` the reduced copy,
`out_buf.buf[0]` the frame (addresses physical, UV after Y). Palette,
scaler filters (by ratio: 1.00×, 1.25× … 4×, 5×, 6×, 7×, 8×), sharpen and
MRNR come from the `/dev/kflow_vpe` settings.

## /dev/kflow_vpe

Magic `'v'`; every number encodes the SDK's pointer argument (4 bytes in
AArch32, 8 in AArch64: `0x4004766f` / `0x4008766f`) except `HW_SPEC_INFO`.
Sizes are what the NA51103 handlers copy [bin `vpe_*_ioctl`; AArch64: the
NBD80N36RA-KL-V3's kflow_vpe.ko 1.0.13 and its App], AArch64 sizes after a
slash where the buffer address (8 bytes there) changes the structure; "fd" is an em fd of type 0x40, indexed as chip × engines ×
minors + engine × minors + minor (out of range: -EINVAL).

| nr | command (GET = `_IOWR`, SET = `_IOW`) | bytes | |
|---|---|---|---|
| 100 | GET/SET_PIPE_MODE | 8 | per fd, mode 0..5 |
| 111 | GET/SET_MRNR_ENABLE | 8 | per fd |
| 112 | GET/SET_MRNR_INFO | 100 | per fd |
| 113 | GET/SET_MRNR_EDGE_MAP | 8 | per fd, NA51103 only: four bytes |
| 121 | GET/SET_TMNR_ENABLE | 8 | per fd |
| 122 | GET/SET_TMNR_INFO | 320 | per fd |
| 123 | GET/SET_TMNR_MAP_INDEX | 12 | per fd |
| 124, 125 | GET_TMNR_STA_INFO / _DATA | | no handler (-EINVAL), as the vendor |
| 126 | GET/SET_TMNR_MTN_BUF | 16 / 24 | per fd, NA51103: one buffer |
| 130 | GET/SET_SHARPEN_ENABLE | 8 | per fd |
| 131 | GET/SET_SHARPEN_INFO | 32 | per fd |
| 132 | GET/SET_SHARPEN_TUNE_OUT | 8 | per fd |
| 140 | GET/SET_SCA_INFO | 148 | global (algorithms, 17 low-pass entries) |
| 180 | GET/SET_SCA_WK_BUF | 16 / 24 | per fd |
| 181 | GET/SET_SCA_YUV_RANGE | 8 | per fd (4: from the job) |
| 182 | GET/SET_SCA_UV_SWAP | 8 | per fd, NA51103 only |
| 200 | GET/SET_PALETTE_INFO | 4 | global, index 0..7 |
| 201 | GET/SET_MASK_WIN_INFO | 48 | per fd, index 0..7 |
| 202 | GET/SET_MASK_PARAM_INFO | 20 | per fd, NA51103: no bitmap field |
| 204 | GET/SET_MASK_MOSAIC_SIZE | 12 | per fd |
| 207 | GET/SET_PATTERN_IMAGE | 24 / 32 | global, index 0..4 |
| 208 | GET/SET_PATTERN_SEL | 28 | per fd |
| 217 | SET_INIT_PARAM | 24 | (re)initialise (chips, engines, minors) |
| 218 | SET_UNINIT | 0 | |
| 219 | GET_HW_SPEC_INFO (`0xc03076db`) | 48 | NA51103: two "valid" bytes at 44/45 |
| 220, 221, 222, 225 | SET_MRNR/TMNR/SHARPEN/MASK_REL_FD | 4 | reset the fd's settings |

Not on NA51103 (no handler): motion detection (210..216), edge smooth
(141), mask bitmap (203). `GET_HW_SPEC_INFO` [bin `vpe_sca_get_hw_info`]:
sources 64..8192 (64..4096 with `VPE_FEATURE_ROT`), outputs 64..8192, and
the alignments of the driver's tables:

| source | bg w/h | crop x/y/w/h | | output | bg w/h | window | result | hole |
|---|---|---|---|---|---|---|---|---|
| 4:2:2 | 8/2 | 2/2/8/2 | | 4:2:2 | 8/2 | 2/2/2/2 | 2/2/2/2 | 2/2/2/2 |
| NV12 | 16/2 | 2/2/8/2 | | NV12 | 16/2 | 2/2/2/2 | 2/2/2/2 | 2/2/2/2 |
| SCE | 32/2 | 2/2/8/2 | | SCE, 420HEVC | 32/2 | 32/2/32/2 | 2/2/2/2 | 32/2/32/2 |
| 16×2 | 16/4 | 2/2/8/2 | | Y-SCE | 16/2 | 2/2/2/2 | 2/2/2/2 | 2/2/2/2 |

## In qemu-bench

The VPE model (`nvt-engine`, `scaler=on`) does the work at every
"next" and at the end of a list, from the registers then: per output, a
nearest-neighbour scale of the column's part of the (turned, flipped)
source (0x800 x and
width, the processed part's y and height 0x020 / 0x01C, the scaler crop
+0x1C / +0x60) into the column's part of the window (+0x50 wide at
+0x54 x, +0x08 high at +0x10 y, in the +0x0C frame at 0x360), minus the
hole, within the result region; or a fill with the output's background
palette entry when 0x008 [12:10] is 0. The open driver's fill job (no
source) programs format 0; on silicon what a format-0 job without a
source does is not known (the NVR's "clear window" jobs are what the
model was written from).

The model ignores the steps and the column phase (+0x24, +0x68: it maps
the scaler crop to the window part linearly). It reads a source of
format 7 as the H.265 decoder's 16x2 tiles (a line of two rows, 32-byte
tiles of 16 bytes of each; `nvt-h26xdec hevc-16x2=on`) and SCE (3) as
the plain picture, and writes an output's format [13:11]: 0 packed
4:2:2, 2 NV12, 3 / 4 plain, 5 ("420HEVC") 16x2 tiles. Before the scale
it does what 0x004 / 0x008 turn on (qemu-bench's docs/novatek.md, "VPE
pixel work"): rotation and flips (the engine's frame, as above) and the
privacy masks (windows, outside, outline, alpha, mosaic) exactly, by its
own definitions; TMNR (toward the reference read at 0x310, the result
written to 0x318; the noise model, the 3D LUT, dithering, false-colour
suppression; the motion buffers 0x320 / 0x328 read and written, a bit
per 8x8 block), sharpening, MRNR and range conversion as approximations
that follow the registers. `tests/vpe_selftest pixels=1` checks them
through open_kdrv_vpe (`model_columns=1`: a flipped and a turned job of
several columns too). The model before the column support (the base
qemu-bench of this tree) did one scale from the final registers with
12-bit sizes and 0x800 [15:0] as the stride: there only single-column
jobs with a full-width crop at x = y = 0 come out right.
