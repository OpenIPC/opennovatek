# 2D engines: SSCA, AGE and /dev/kflow_gfx

NA51103's two 2D engines and the HDAL path to them, as `open_kdrv_ssca`,
`open_kdrv_age` and `open_kflow_gfx` use them.

Sources, cited per fact below:

- **[V]** the vendor modules of the Xiongmai NA51103 build
  (`kdrv_ssca.ko` 1.00.01, `kdrv_age.ko` 1.00.05, `kflow_gfx.ko` v1.10,
  4.19.148): register accessors (`ssca_eng_set_*_buf_reg`,
  `age_eng_set_*_buf_reg`), triggers, interrupt handlers, list writers
  (`*_drv_ll_*`), `gfx_flow_ioctl` and `gfx_transfer_*`.
- **[68]** NA51068's GPL SDK, `u_driver/source/2d_lib/ssca_reg.h` (the
  NT9832x SSCA, driven from user space there).
- **[Q]** qemu-bench's `nvt-engine` (`hw/misc/nvt-engine.c`,
  `na51103_engines[]` in `hw/arm/novatek.c`), written from the same
  vendor modules.
- **[P]** register lists recorded from the vendor modules themselves:
  `tools/gfx_probe` runs 1027 jobs (every AGE format pair and type,
  rotations, fills, blending options, SSCA sizes and formats) through
  the stock `kflow_gfx.ko` / `kdrv_ssca.ko` / `kdrv_age.ko` on the stock
  4.19 kernel in qemu-bench, whose `nvt-engine trace=on` logs every list
  command. The open modules, run through the same probe, write the same
  lists: all 658 AGE and 232 SSCA jobs the vendor ran, command for
  command (the SSCA's padding repeats aside), and refuse the same 136.
- **[DT]** the boards' device tree: `ssca@f0310000` (`"nvt,ssca"`, size
  0xD0, SPI 74, clock `f0310000.ssca`), `age@f03a0000` (`"nvt,age"`,
  size 0x424, SPI 16, clock `f03a0000.age`).

## Job flow

```
user (hd_gfx_scale, ...)          ioctl(/dev/kflow_gfx, IOCTL_GFX_*, {job_num, arrays})
open_kflow_gfx                    copy + check the arrays, head + job_num cfgs (ms caches),
                                  head->cb_sts = 1, {ssca,age}_drv_ctl_put_job(head) == 7,
                                  wait (3 s) for cb_sts != 1
open_kdrv_ssca / open_kdrv_age    queue (max_job_queue_num); worker: per cfg build the
                                  link list, fire, wait for the interrupt (1 s), cfg->status
                                  4 / 6; then head->callback(head)
open_kflow_gfx callback           cb_sts = 2 if every cfg is 4, else -1; wake the ioctl
```

The head (0x28 bytes) and the configurations are the vendor's layouts
**[V]** (`ssca_flow_prepare_job` / `age_flow_prepare_job`, the
drivers' `put_job` and interrupt callbacks), in
`include/kdrv_gfx2d/`:

| Head | Offset | |
|---|---|---|
| chip, eng, job_id | 0x00, 0x04, 0x08 | |
| job_num | 0x0C (u16) | entries on cfg_list (checked by put_job) |
| cfg_list | 0x10 | configurations, linked through their `list` |
| callback | 0x18 | required; called once per job |
| cb_sts | 0x1C | kflow_gfx's: 1 pending, 2 done, -1 failed |
| node | 0x20 | kflow_gfx's list of jobs in flight |

Configuration status values (the vendors' state names) **[V]**: 0 IDLE,
1 QUEUE, 2 PROC, 3 PEND, 4 DONE, 5 FLUSH, 6 ERR; `put_job` returns 7
("OK") or 6. A refused job (`ssca_drv_ctl_put_job_err`) has every
configuration set to 6 and its callback called before `put_job`
returns.

## SSCA

### Registers

The layout up to 0x094 is NA51068's **[68]**; NA51103 adds the address
high bits, UV addresses and the list at 0x098..0x0AC **[V]**.

| Offset | Bits | |
|---|---|---|
| 0x000 CTRL | 0 | soft reset (set, then clear) |
| | 1 | start a single job; reads 1 until it ends (`ssca_eng_get_frm_end_sts`) |
| | 8 | run the link list at 0x0AC |
| | 16 | stop the link list |
| 0x004 CFG | 3:0, 7:4 | input, output format (below) |
| | 8, 9, 11:10 | output dither enable, op, mode |
| | 12, 13 | scaling, integral image |
| | 17:16, 19:18 | input, output YUV type (0 full range, 1 BT.601, 2 BT.709) |
| | 27:20 | alpha of ARGB1555's 1 (0xFF) |
| | 28, 29 | output UV H / V op mode |
| 0x008 INTEN | 31, 30 | list end, frame end |
| 0x00C INTSTS | 31, 30 | the same; write 1 to clear |
| 0x020 | 10:0, 28:16 | input width (11 bits on NA51103), height |
| 0x028 | 19:0, 31:28 | input line offset, input address bits 35:32 |
| 0x02C | | input (Y) address |
| 0x030 | 8:0, 31:16 | initial horizontal sample: integer, fraction |
| 0x034 | 0, 1, 6:2, 11:7 | H up, V up, H down rate, V down rate (5 bits each on NA51103) |
| 0x038 | 15:0, 31:16 | H, V scale factor |
| 0x03C / 0x040 | 9:0, 25:16 | H low-pass taps Y: c0, c1 / c2, c3 |
| 0x044 / 0x048 | | V taps Y |
| 0x04C / 0x050 | | H taps UV; 0x04C [29:28] H UV mode, [31:30] V UV mode |
| 0x054 / 0x058 | | V taps UV |
| 0x05C | 7:0, 15:8 | alpha threshold (ARGB out), alpha value (YUV in, ARGB out) |
| 0x060 | A, Y, U, V bytes | H weights |
| 0x064 | 12:0, 28:16 | output width, height |
| 0x068 | bytes | Y min, Y max, U min, U max |
| 0x06C | bytes | V min, V max |
| 0x070 | 19:0, 31:28 | output line offset, address bits 35:32 |
| 0x074 | | output (Y) address |
| 0x080..0x08C | | H / V taps alpha |
| 0x090 | A, Y, U, V bytes | V weights |
| 0x094 | 18:0, 23:20 | dither init, seed threshold |
| 0x098 / 0x09C | [31:28] / all | input UV address bits 35:32 / 31:0 |
| 0x0A0 / 0x0A4 | | output UV address |
| 0x0A8 / 0x0AC | [31:28] / all | link list address bits 35:32 / 31:0 |

Formats **[V]** (`ssca_drv_uti_get_fmt_str`, alignment table): 0 Y8,
1 422VYUY, 2 422UYVY, 3 422YUYV, 4 422YVYU, 5 420SP_UV, 6 420SP_VU,
7 ARGB8888, 8 ARGB1555; widths even for 1..6, heights even for 5, 6.
Limits **[V]** (`ssca_drv_flow_proc`): 4..4096 each side (integral:
input width up to 1024), 16x at most either way, Y8 input only to Y8.

### Sequences **[V]**

- Open: INTEN 0; INTSTS 0xC0000001; CTRL bit 0 set, then cleared.
- List: 0x0A8 = 0 (high bits), 0x0AC = address, then CTRL = (CTRL &
  ~0x102) | 0x100. Single: CTRL |= 2.
- Interrupt: read INTSTS, write the value back; bit 30 is what the
  vendor's list path completes on, bit 31 its single-job path.
- Each stripe's register set **[P]** starts with CTRL = 0 and is written
  in register order; `YUV_OUT_TYPE` is the input picture's type, like
  `YUV_IN_TYPE` (the output picture's type is not used).

### Scaling values **[V]**

- Rate, per direction: `up = in < out`; factor = ((in - 1) << 16) /
  (out - 1), its low 16 bits in 0x038; down rate = (in - 1) / (out - 1)
  - 1 when scaling down, else 0. One output pixel advances
  `(down rate + 1) + factor / 65536` input pixels scaling down,
  `factor / 65536` scaling up.
- Taps: r = in * 1024 / out; row 0 below 0x434 (1.05x), then one row
  per 0x100 up to row 12; 13 rows of {c0, c1, c2, c3} of a symmetric
  7-tap filter summing to 64, from {0,0,0,64} to {3,8,13,16}
  (`ssca_lpf_tab` in `kdrv_ssca/ssca_logic.h`). The same taps go to Y,
  UV and alpha; UV modes 2 and 2.
- Clamps 16..235 (Y) and 16..240 (UV) for limited-range YUV input,
  else 0..255; weights 0xFF.
- Alpha value 0xFF, or the input's `alpha` for YUV in, ARGB out.

### Stripes

The input width field has 11 bits, so wide pictures are scaled in
vertical stripes: the vendor cuts the input into stripes of 1024
pixels (896 if the last one would be no wider than the 64-pixel
overlap) overlapping by 64, at most five, each a full register set
with its own input / output address offsets, widths and initial
sample (0x030) **[V]** (`ssca_eng_cal_stripe_scale_rate`). The open
driver's planner (`ssca_plan_stripes`) cuts the input the same way and
gives each stripe the output pixels whose source position lies at
least 2 pixels before its right edge less a quarter of the overlap
(an even count but for the last stripe); in all 232 recorded jobs
(12 sizes up to five stripes, 9 x 9 formats x 3 types) its stripes and
registers are the vendor's **[P]**.

### Link list **[V]** (`ssca_drv_ll_*`) **[Q]**

64-bit commands, low word first, 16-byte aligned:

| High word | Low word | |
|---|---|---|
| `0x8F000000 \| offset` (12:0) | value | write a register (`F`: byte enables) |
| `0x20000000 \| addr >> 24` | `addr << 8 \| id` | run the registers set so far, continue at addr (16-byte aligned) |
| 0 | id (3:0) | run them and end the list |

The vendor (and this driver) puts one register set per stripe, a
"next" to the following command between stripes (repeating the last
write when that address would not be 16-byte aligned) and an end after
the last; each set enables the frame-end interrupt.

## AGE

### Registers **[V]** (`age_eng_*`) **[P]**

| Offset | Bits | |
|---|---|---|
| 0x000 CTRL | 0 | start (single mode; the list writes it) |
| | 31..27 | set by the soft reset (CTRL[31:24] \|= 0xE8) |
| 0x004 | 0, 4, 9 | single mode: source 1 busy, source 2 busy, engine busy |
| 0x018, 0x01C, 0x020 | | source 1 unpack words (format table below); 0x020 [31:24] / [23:16] the two values of a 1-bit alpha |
| 0x024..0x02C | 3 x 10 bits | source 1 colour matrix, one row per word ([9:0], [19:10], [29:20]) |
| 0x030 | 8:0 | the matrix's sign bits (3 x row + column), above them offsets |
| 0x034 | | offsets |
| 0x038, 0x03C, 0x040 | | source 1 plane addresses |
| 0x044, 0x048, 0x04C | | source 2 plane addresses |
| 0x054 | 15:0, 31:16 | line offsets: source 1 planes 0, 1 |
| 0x058 | 15:0, 31:16 | source 1 plane 2, source 2 plane 0 |
| 0x05C | 15:0, 31:16 | source 2 planes 1, 2 |
| 0x060..0x07C | | source 2: unpack words and matrix, as 0x018..0x034 (0x060 = 0 without a picture) |
| 0x080 | 0, 19, 21 | source 1 flow: pass = bit 19; flip/rotate = bits 0 and 21 |
| | 18:16 | rotation: 0, 90, 180, 270 clockwise; 4..7 the same, then mirrored top-bottom (see below) |
| | 20 | source 2 is a picture |
| 0x0A4, 0x0A8 | 15:0, 31:16 | source, destination size, minus 1 (up to 0x7FFF); the same when rotating |
| 0x0C0 | 2 | pattern generator (source 2) |
| 0x0D0 | | pattern: 0xFFFFFFFF (gradient boundary); 0x0D4..0x0F0 gradient, 0 |
| 0x0E0 | | the pattern colour, its bytes reversed |
| 0x0F8 | | 0 (written unless the job is a pattern alone) |
| 0x0FC | 14:12 | interrupt enables: 0x1000 list mode, 0x3000 single |
| 0x100 | 1:0 | blend mode (2 without blending); option bits below |
| 0x104 | | Porter-Duff factors by blend type (table below) |
| 0x108, 0x10C | | written 0 with some blend options |
| 0x110 | | four blend bytes |
| 0x114 | 27 | blend option |
| 0x11C | 1:0 | dither (0) |
| 0x120..0x128 | 3 x 10 bits | output colour matrix |
| 0x12C | 8:0 | its sign bits; 0x4000_0000 |
| 0x130 | | its offsets |
| 0x134..0x140 | | output pack words (format table); 0x13C [2:0] output planes |
| 0x14C, 0x150, 0x154 | | destination plane addresses |
| 0x158 | 15:0, 31:16 | destination line offsets 0, 1 |
| 0x15C | 15:0 | destination line offset 2 (bits 19:16 of the others above) |
| 0x160 | | 0 |
| 0x400 | 31 | reset |
| 0x404 | 0, 1 | list mode: still busy, op code error (read, never written back) |
| 0x410 | | nonzero once in list mode (the handler's mode test) |
| 0x418, 0x420 | | list address, bits 35:32 |
| 0x41C | | list fire: 0x1000, then 0x30101 |

Format codes **[V]** (`age_drv_uti_get_fmt_str`): a 46-entry table,
code `index << 24 | flags << 16 | engine code` (flag bit 22 RGB order
swapped, bit 20 VU order, [19:18] 1 for RGB); kdrv_age's own table has
a 21-byte row per engine code (planes, channel planes, bits per
channel, subsampling, per-plane byte widths).

Rotation modes: the stock App's HDAL maps HD_VIDEO_DIR_ROTATE_90 /
180 / 270 (clockwise, hd_type.h) to 1 / 2 / 3, MIRRORY to 4, MIRRORX
to 6, MIRRORY | ROTATE_90 to 5 and MIRRORY | ROTATE_270 to 7. Mode 4 is
therefore a top-bottom mirror and 6 (flip + 180) a left-right one; for
5 and 7 the App fixes only the names, `tools/gfx_test pixels` assumes
"rotate clockwise, then mirror top-bottom".

### Formats **[P]**

The twelve kflow_gfx passes on. Raw order: the colour channel each of
the three unpacked channels is, R G B = 0 1 2 and Y U V = 0 1 2.

| Format | Planes (bytes/pixel) | Class | Raw order | Unpack 0x018 / 0x01C / 0x020 | Pack 0x134 / 0x138 / 0x13C / 0x140 |
|---|---|---|---|---|---|
| ARGB8888 0x05040005 | 1 (4) | RGB | 0 1 2 | 30000301 77770000 000000FF | 00000000 00081018 00000301 0 |
| ARGB1555 0x09040009 | 1 (2) | RGB | 0 1 2 | 10000301 04440A00 000040FF + alpha | 00033370 00050A0F 00000101 0 |
| RGBA5551 0x0B04000B | 1 (2) | RGB | 0 1 2 | 10000301 04440A00 000043FF + alpha | 00073333 0001060B 00000101 0 |
| BGR 0x0D04000D | 1 (3) | RGB | 0 1 2 | 20000301 07770F00 00FF20FF | FF100000 00081018 00000201 0 |
| RGB 0x0D44000D | 1 (3) | RGB | 2 1 0 | 20000301 07770F00 00FF20FF | FF100000 00081018 00000201 0 |
| R_G_B 0x10440010 | 3 (1, 1, 1) | RGB | 2 1 0 | 01211107 07770900 00FF20FF (source 2 only) | FF100000 00081018 02100007 21 |
| YUV 0x14000014 | 1 (3) | YUV | 2 1 0 | 20000301 07770F00 00FF20FF | FF100000 00081018 00000201 0 |
| YUV_A 0x2C000024 | 2 (3, 1) | YUV | 2 1 0 | 20012203 77770300 000000FF | 00000000 00081018 00100203 1 |
| Y_UV_420 0x15000015 | 2 (1, 1/2 lines) | YUV | 2 1 0 | 00012233 07770D01 00FF20FF | FF100000 00081018 00101003 3001 |
| Y_VU_420 0x1D100015 | 2 (1, 1/2 lines) | YUV | 1 2 0 | 00012233 07770D01 00FF20FF | FF100000 00081018 00101003 3001 |
| Y 0x2500001D | 1 (1) | YUV | 0 1 2 | 00000301 00070500 00FF20FF | FF100000 00080808 00000001 0 |
| UYVY 0x28000020 | 1 (2) | YUV | 0 1 2 | 10000311 077700C0 00FF20FF (source only) | (not an output) |

"+ alpha": source 1's two alpha bytes in 0x020 [31:24] and [23:16].
The vendor refuses R_G_B as source 1, UYVY as destination (and so
UYVY rotation), any destination with `dith_en` set, and gradient
patterns; the open driver refuses the same.

### Colour conversion **[P]**

Matrices are chosen by the **destination's** type (0 full range, 1
BT.601, 2 BT.709), for both directions. Coefficients are 10-bit
magnitudes in 1/256; the sign bit of row r, column c is bit 3r + c of
the block's fourth word.

YUV -> RGB (rows R, G, B; columns Y, U, V; G's U and V negative):

| Type | R | G | B | 4th word (above the signs) | 5th word |
|---|---|---|---|---|---|
| 0 | 100, 0, 167 | 100, 058, 0B7 | 100, 1C6, 0 | 59BA1400 | 716843BB |
| 1 | 12A, 0, 199 | 12A, 064, 0D0 | 12A, 204, 0 | 709E1400 | 8B94429F |
| 2 | 12A, 0, 1CC | 12A, 037, 089 | 12A, 21D, 0 | 7C521400 | 907F2685 |

RGB -> YUV (rows Y, U, V; columns R, G, B; U's R, G and V's G, B
negative):

| Type | Y | U | V | 4th word | 5th word |
|---|---|---|---|---|---|
| 0 | 04D, 096, 01D | 02B, 055, 080 | 080, 06B, 015 | 40000000 | 00004000 |
| 1 | 042, 081, 019 | 026, 04A, 070 | 070, 05E, 012 | 40000000 | 08004000 |
| 2 | 02F, 09D, 010 | 01A, 057, 070 | 070, 066, 00A | 40000000 | 08004000 |

How the two blocks are filled:

- Input block (0x024..0x034 for source 1): with a YUV source and an
  RGB destination, YUV -> RGB with its columns in the source's raw order
  (row r, column j = matrix[r][raw[j]]); otherwise a permutation, row k
  = 0x100 in the column j whose raw[j] is k, fourth and fifth words 0.
- Output block (0x120..0x130): with an RGB source and a YUV
  destination, RGB -> YUV with its rows in the destination's raw order
  (row i = matrix[raw[i]]); otherwise row i = 0x100 in column raw[i].
  Special case: an RGB source to Y gets 0x10000000 in all three rows
  (channel 2), no conversion.
- "RGB source" is source 1's class; with no source 1 (a pattern, or a
  picture in source 2 alone) the output stage takes RGB: a fill's colour
  is ARGB, converted for a YUV destination.
- Offsets: the fourth word [31:23] and the fifth word [15:7] and
  [31:23] hold one 9-bit magnitude per row. Output block: 128, 128 and
  0 (type 0) or 16 for the Y row (rows V U Y): chroma + 128, limited Y
  + 16. Input block: the matrix applied to the input offsets, R and B
  subtracted, G added: type 0 179, 135, 226 (chroma - 128); type 1
  225, 133, 279; type 2 248, 77, 288 (Y - 16 too; within 2 of what
  1.164 (Y - 16) and the chroma - 128 give through the matrix).
- Source 2's input block (0x06C..0x07C) was only seen with a
  permutation (same-class jobs); the open driver writes the
  permutation.

### Blending **[P]**

Without blending 0x100 = 2, 0x104 = 0x10001000 (src) with a source 1,
else 0x01000100 (dst). With `blend.en`: 0x100 [1:0] = mode, 0x104 =

| Type | 0x104 | Type | 0x104 |
|---|---|---|---|
| 0 none | 45002300 | 7 src_out | 70005000 |
| 1 clear | 00000000 | 8 dst_out | 05000300 |
| 2 src | 10001000 | 9 src_atop | 65004300 |
| 3 src_over | 15001300 | 10 dst_atop | 74005200 |
| 4 dst_over | 71005100 | 11 add | 11001100 |
| 5 src_in | 60004000 | 12 xor | 75005300 |
| 6 dst_in | 04000200 | 13 dst | 01000100 |

Each 0x104 byte pair is (source factor << 4) | destination factor:
[31:24] for the colour, [15:8] for the alpha. Colour codes: 0 zero, 1
one, 4 alpha_src, 5 1 - alpha_src, 6 alpha_dst, 7 1 - alpha_dst; alpha
codes: 0, 1, 2 alpha_src, 3 1 - alpha_src, 4 alpha_dst, 5 1 - alpha_dst.
So src_over (one, 1 - alpha_src) takes source 1 as premultiplied, while
type 0 "none" (alpha_src, 1 - alpha_src) is plain alpha blending.

And, by bytes of the driver's blending block (seen with the values 0
and 1; other values left nothing): byte 0x01 = 1 sets 0x100 [29:28]
and writes 0x108 = 0; 0x08 = 1 / 0x09 = 1 set 0x100 bit 24 / 25 and
write 0x10C = 0; 0x18, 0x1D, 0x1C = 1 set 0x100 bit 4, 8, 12; 0x24,
0x25, 0x26 = 1 set 0x104 bits 2:0, 4, 5; 0x27 = 1 sets 0x114 bit 27;
bytes 0x14, 0x19, 0x1A, 0x1B go to 0x110 [31:24], [23:16], [15:8],
[7:0]. The colour-key bytes of source 1 and of the destination changed
nothing in the recorded lists.

### Register sets **[P]**

The vendor writes, in register order: source 1's 0x018..0x040, 0x054;
0x058 with a source 1 or a source 2 picture; a source 2 picture's
0x044..0x04C, 0x05C, 0x060..0x07C (else 0x060 = 0); 0x080, 0x0A4,
0x0A8, 0x0C0, 0x0D0..0x0F0, 0x0F8 (not for a pattern alone), 0x0FC,
0x100, 0x104 (0x108 / 0x10C with the options above), 0x110, 0x114,
0x11C, 0x120..0x160; then CTRL = 1, the wait and the end.
`age_program()` writes exactly these.

### Sequences **[V]**

- Open: 0x004 read (0xFFFFFFFF means no engine), 0x400 |=
  1 << 31, CTRL[31:24] |= 0xE8.
- List: 0x418 = address, 0x420 = 0, 0x41C = 0x1000, 0x41C = 0x30101.
- Interrupt (list mode, 0x410 != 0): read 0x404, never written back.
  Bit 0 set: the list is still running, the handler does nothing (the
  vendor's `age_drv_ctl_isr_cb_ll` returns early, its jobs stay
  pending). Bit 0 clear: the list is over, its jobs done; bit 1 (op code
  error) is only reported. Single mode (0x410 = 0): 0x004 bit 9 set
  means still busy.

### Link list **[V]** (`age_drv_ll_*`) **[Q]**

| High word | Low word | |
|---|---|---|
| `0x01000000 \| offset >> 2` | value | write a register |
| `0x07010001` | event (0x200: idle) | wait for the event |
| `0x06010000` | address | continue there |
| 0 | 0 | end |

A job's list is its register writes, then `{0x01000000, 1}` (CTRL =
1: start), `{0x07010001, 0x200}` (wait until idle) and the end (the
vendor's `age_drv_ll_fire_null_cmd`; `_fire_next_cmd` ends with a
"continue" instead).

### Job configuration (0xFC bytes) **[V]**

Source 1 (0x00, 0x30 bytes): en, plane addresses (3), ddr id, width,
height, line offsets (3), format, YUV type, op (0 pass, 1 flip/rotate),
mode (rotation), two alpha bytes. Source 2 (0x30, 0x6C bytes): en,
pat_en, the same picture fields, mode (0 colour, 1 gradient), 64 bytes
of pattern data (the colour in bytes 0..3, or three 16-byte gradient
steps). Destination (0x9C, 0x28 bytes): addresses, ddr id, format, line
offsets, type, dither enable, colour key. Blending (0xC4, 0x2C bytes):
en, source 1 alpha and key, mode, type (0..13: none, clear, src,
src_over, dst_over, src_in, dst_in, src_out, dst_out, src_atop,
dst_atop, add, xor, dst). Status 0xF0, list 0xF4. The destination is
source 1's size (h x w for 90/270 degrees), else source 2's.

## /dev/kflow_gfx

Misc device; one ioctl at a time **[V]** (`gfx_flow_ioctl`). Arguments
are user pointers; `job_num` 1..256. The table is AArch32's; in AArch64
(the vendor's AArch64 build, v1.13) the pointers and the pictures'
physical addresses are 8 bytes: `IOCTL_GFX_SCA` 0xC0184701, the AGE
commands 0xC028470x, entries 40 (SSCA), 72, 128, 44, 56 bytes.

| Number | Name | Argument | Arrays (bytes per entry) |
|---|---|---|---|
| 0xC00C4701 | IOCTL_GFX_SCA | `{job_num, in, out}` | in 28, out 28 |
| 0xC0144702 | IOCTL_GFX_AGE_COPY | `{job_num, src1, src2, blend, dst}` | 52, 108, 44, 40 |
| 0xC0144703 | IOCTL_GFX_AGE_DRAW_RECT | same | src2, dst |
| 0xC0144704 | IOCTL_GFX_AGE_DRAW_LINE | same | src2, dst |
| 0xC0144705 | IOCTL_GFX_AGE_ROTATE | same | src1, dst |
| 0xC01C4706 | IOCTL_GFX_GET_SYSCAPS | 7 words out | {16, 4, 4, 4096, 4096, 2, 2} |

The names are the HDAL's (the stock App's strings); no SDK header has
them. SSCA picture (28 bytes, also the driver's): Y / UV address, ddr
id (0x08), width (0x0A), height (0x0C), line offset (0x0E), format
(0x10), YUV type (0x14), alpha value in / alpha threshold out (0x18).
The AGE arrays are converted into the configuration **[V]**: user
formats mapped to engine formats (0x03040003 ARGB8888, 0x05040005
ARGB1555, 0x07040007 RGBA5551, 0x09040009 BGR, 0x09440009 RGB,
0x0C44000C R_G_B, 0x10000010 YUV, 0x10040010 YUV_A, 0x11000011
Y_UV_420, 0x19100011 Y_VU_420, 0x21000019 Y, 0x2400001C UYVY), source
1's third plane dropped (52 -> 48 bytes), the blending block's bytes
moved (`gfx_age_blend()` in `kflow_gfx/gfx_logic.h`).

Return values **[V]**: 0; -4 bad `job_num`, job refused, failed or timed
out; -2 an array unreadable or with a format / type out of range; -5
no memory; -14 unknown command or argument not readable.

## In qemu-bench **[Q]**

Both engines are `nvt-engine`s that run the lists' register writes and
raise the interrupt: SSCA list fired by CTRL bit 8 (single job bit 1),
status 0x0C bits 31 and 30 set; AGE list fired by 0x41C bit 0, 0x404
reading 1 while it runs and 0 at its end (the interrupt drops when it
is read), 0x410 = 1. In the build with `work=ssca` (SP/qb-vp, ac86d36)
the SSCA also scales, nearest neighbour, at every "next" and at the
end, which `tools/gfx_test pixels` checks (Y8 over two and NV12, UYVY
over four input stripes). From 95d498c the AGE draws too; `gfx_test
pixels` checks ARGB8888 copies to ARGB8888, NV12 and ARGB1555 and back
from NV12 (BT.601 limited), fills on ARGB8888 and NV12, the eight
rotate / flip modes and a src_over blend. On 95d498c modes 4 and 6 fail:
the model mirrors left-right for 4 and top-bottom for 6, the App's
mapping says the opposite.
`tools/gfx_test all` runs every ioctl, `tools/gfx_probe` the recording
matrix above.
