# OSG: on-screen graphics engine (kdrv_osg, kflow_osg)

Written from the Xiongmai NA51103 builds of `kdrv_videoosg/kdrv_osg.ko`
(v2.09.08) and `kflow_videoosg/kflow_osg.ko` (v3.0.3.000), both boards
(AHB80N04R-MH-V3, YK-NBD80N32RA-KL-V3), with the register and structure
names of the NA51068 SDK's GPL headers (`kdrv_videoosg/osg_drv_reg_int.h`,
`osg_drv_ctl.h`, `osg_drv_limit.h`, `kflow_videoosg/osg_ioctl.h`). Every
offset and field below was checked against the NA51103 binaries (their
`osg_drv_eng_gen_*`, `osg_drv_ll_*`, `osg_drv_eng_isr_all`,
`osg_drv_eng_init_all`, `osg_*_data_process`, `osg_*_ioctl` functions);
"SDK" marks what only the header says. qemu-bench's `nvt-osg` model
(`hw/misc/nvt-engine.c`, `na51103_engines[]` in `hw/arm/novatek.c`) was
written from the same driver and agrees with the list format and the
fire/status registers. [kdrv_osg/README.md](../kdrv_osg/README.md) and
[kflow_osg/README.md](../kflow_osg/README.md) say what the open modules do.

## What it does

The OSG draws into a YUV picture in DDR, in place: a **graphic**
(ARGB1555, ARGB8888 or a 1/2/4-bit palette picture, optionally rotated by
90/270 degrees, blended with foreground/background alpha and a colour key),
a **mask** (a solid or hollow rectangle of one YCbCr colour) or a
**mosaic** (the area pixelated in 8/16/32/64-pixel blocks). One job draws
one window. Targets: 4:2:2 packed, 4:2:0 semi-planar (raster), 4:2:2/4:2:0
macroblock scan, 4:2:2/4:2:0 SCE (compressed).

## Device

`osg@f0300000`, `"nvt,nvt_osg"`, 4 KiB, `GIC_SPI 10` (the vendor names the
IRQ `osg_chip<n>`), clock `f0300000.osg` (`clock-names`), no `device-id`
in the board tree (the vendor warns and takes 0). The vendor only
prepares/enables the clock and reads its rate; it does not re-parent it.
With `gating_en=1` (default) the clock is enabled while lists run.

## Registers

| Off | Name | Fields |
|---|---|---|
| 0x000 | GLB | 0 EN; 1 PROC_MODE (1 link list); 2 KEY_ALPHA (colour key compares alpha); 3 FIRE (single job start); 4 GRAPH_ROT (single job: rotation pass); 5 GRAPH_DROP (module parameter `graphic_drop`); [8:7] DISP_MODE = operation (0 graph, 1 mask, 2 mosaic); 11 SCE target; 13 IMG_TYPE (1 = 4:2:0); [15:14] ROT_MODE (0 raster, 1 MB, 2 MB 270°, 3 MB 90°); [17:16] DONE_INTR_MODE (1 once per list, 2 per single job); 18 ERR_INTR; 23 KEY_EN; 24 DMA_DIS; [28:26] GRAPH_TYPE (source format 0..4); 31 SOFTWARE_RESET. SDK also: 9/10 field mode, 19 warn int, 20 timeout disable, 21 buffer check disable, 22 buffer clear, 25 early terminate, 29/30 resets |
| 0x00c | TAR0 | [12:0] target height; [29:16] chroma line offset (2 for a 4:2:0 SCE target whose width is not 64-aligned, else 0) |
| 0x010 | TAR1 | target address (word aligned) |
| 0x014 | TAR2 | [12:0] target width; [29:16] line offset (as TAR0) |
| 0x018 | GRA0 | graphic address (8-byte aligned) |
| 0x01c | GRA1 | [12:0] width, [28:16] height: of the graphic, mask or mosaic strip |
| 0x020 | DSP0 | [12:0] x, [28:16] y of the window |
| 0x024 | DSP1 | [2:0] background alpha, [6:4] foreground alpha (0..7 = 0, 12.5 … 75, 100 %); 8 edge mode, 9 chroma swap (0); 16 mask hollow; [18:17] hollow border (2/4/6/8 px); [21:20] mosaic block (8/16/32/64) |
| 0x028 | MSK | mask colour: [7:0] Cb, [15:8] Y0, [23:16] Cr, [31:24] Y1 |
| 0x030 | LL | link-list address (8-byte aligned): writing it starts the list |
| 0x040..0x048 | CST0..2 | RGB→YUV coefficients, written at init: 0x000F4B26, 0x0041D5EA, 0x00F5C941 (BT.601) |
| 0x050 | ROT | rotation work buffer (8-byte aligned) |
| 0x060 | CKEY | colour key: [7:0] B, [15:8] G, [23:16] R, [31:24] A |
| 0x070 | INTSTS | 0 done, 1 error, 2 terminated, 3 warning; write the read value back to clear |
| 0x080 | VERSION | read at init (qemu: 0) |
| 0x084 | STATUS0 | bit 0 polled after DMA_DIS (engine idle) |
| 0x08c | STATUS2 | (SDK) done counters |
| 0x0ac | BLEND_OPT | bit 8 = module parameter `graphic_blend_opt` (default 1), written at init |
| 0x100.. | LL_STAT | (SDK) list debug |
| 0x300..0x33c | PAL0..15 | palette, CKEY's layout; written for palette formats |
| 0x340 | LL_H | link-list address bits 35:32 (written 0) |
| 0x344 | ADDR_H | job address bits 35:32 (every job writes 0) |

The SDK's `OSG_DMAC_REG0/1` (0x04/0x08) and `SYSSET` (0x2c) are not
touched by the NA51103 driver.

### Init (per engine, at probe)

GLB = 0, GLB = EN, then link-list mode: `EN | PROC_MODE | DONE_INTR_MODE=1
| ERR_INTR` (0x00050003); single-fire mode (`fire_mode=0`): `EN |
DONE_INTR_MODE=2 | ERR_INTR` (0x00060001). BLEND_OPT, CST0..2.

## Jobs

The register writes of one job, in the vendor's order (the open driver
keeps it):

- **graph**: GLB, TAR1, TAR0, TAR2, GRA0, GRA1, DSP0, DSP1 (bg, fg),
  CKEY (if the key is on), PAL0..15 (palette formats), ADDR_H, ROT (if
  rotated).
- **mask**: GLB, TAR1, TAR0, TAR2, GRA1, DSP0, MSK, DSP1 (fg, hollow,
  border), ADDR_H.
- **mosaic**: GLB, TAR0, TAR1, TAR2, GRA1, DSP0, DSP1 (fg, block), ADDR_H.
  A window wider than the engine takes in one job is drawn as strips of
  at most: 8×8 blocks on raster 4:2:2/4:2:0 2048; on MB targets 512 for 8×8
  (4096 if y is a multiple of 8), 1024 for 16×16 (4096 if y is a multiple
  of 16), 2048 for 32×32; else 4096 (`osg_drv_limit.h`; the driver loops
  over strips, x advancing by the strip width).

GLB is the init value with the job's fields replaced (the vendor reads
the live register and replaces them). Rotation only exists on MB
targets; an SCE target with a rotation mode gets it cleared (vendor
warning). The rotation work buffer holds 16×16 blocks of 256 bytes × bits
per pixel / 8: `osg_drv_uti_cal_rot_buf_size(fmt, w, h) = ⌈w/16⌉·⌈h/16⌉ ·
{512, 1024, 256, 512, 1024}` for ARGB1555, ARGB8888, 1/2/4-bit palette.

Checks the vendor makes before programming (`kdrv_osg`; the open driver
makes them in `osg_cfg_check()`): MB targets 16-aligned, x even, y even on
4:2:0, width a multiple of 4, height even on 4:2:0 or when rotated, the
window inside the target (rotated: w and h swapped), alphas ≤ 7, border ≤
3, block size ≤ 3.

## Link list

64-bit commands, low word first (`osg_drv_ll_write_reg`,
`osg_drv_ll_fire_rot_cmd`, `osg_drv_ll_fire_null_cmd`):

| hi | lo | |
|---|---|---|
| `0x8000F000 \| offset` | value | register write; [31:28] = 8, [15:12] byte enables (all), [11:0] offset |
| `0x20000000` | 0 (next job offset, always 0) | end of a job: run it |
| `0x30000000` | 0 | rotated graphic: run the rotation pass first (followed by `0x20000000`) |
| `0` | table index [3:0] | end of the list |

A list holds jobs back to back, each its writes then its fire command(s),
and ends with the end command. Writing its address to 0x030 (bits 35:32
to 0x340 first) starts it; with DONE_INTR_MODE 1 the done interrupt comes
once at the end of the list. The vendor splits its list memory into
blocks of a fixed number of jobs and queues blocks; the open driver builds
one 32 KiB list per engine at a time (about 400 mask or 140 palette-graphic
jobs) and starts the next list of a longer head when one ends.

Single fire (`fire_mode=0`): the job's writes go to the registers, GLB
FIRE (+ GRAPH_ROT for a rotated graphic) starts it; when GRAPH_ROT is set
at the done interrupt, the handler clears it and sets FIRE again for the
blend pass.

## Interrupt

The handler reads INTSTS and writes it back. Error, terminate or warning
(bits 1..3): GLB |= DMA_DIS, poll STATUS0 bit 0 (vendor: up to 1000 × a
short delay), GLB |= EN | SOFTWARE_RESET, the error callback fails the
list's jobs. Done (bit 0): per DONE_INTR_MODE, the list (or single job)
is finished. The vendor has no timeout on a stuck engine (only a 2 s
utilisation check); the open driver resets it after 1 s.

## Job interface (osg_drv_ctl_put_job)

A head (`struct osg_drv_job_head`, 28 bytes: chip, eng, num, id, list of
job cfgs, callback) of job cfgs (`struct osg_drv_job_cfg`, 148 bytes: op,
target {addr, ddr_id, w, h, fmt}, one of graph/mask/mosaic, sts, list).
NA51103 adds DDR ids to the target and the graphic (+ rotation buffer),
which moves every later field from the SDK layout; offsets in
[`include/kdrv_videoosg/osg_drv_ctl.h`](../include/kdrv_videoosg/osg_drv_ctl.h).
Returns `OSG_DRV_STS_OK` (7) or `OSG_DRV_STS_ERROR` (6); each cfg gets
`DONE` (4) or `ERROR` (6), then `callback(head)`. `kdrv_osg_get(0,
0x12340009)` (NA51103 addition) returns `{chips, engines}` as two bytes;
kflow_osg uses it to clamp its channel count.

## kflow_osg: windows and em jobs

- Entity `kflow_osg`, type 0x41, chips × engines × minors from
  `max_chip_num`, `max_eng_num`, `max_minor_num` (1, 1, 64), clamped to
  the hardware. em type data 0xc bytes; the jobs come from usr_proc's
  `usr_trigger_osg()` (in = out buffer) with properties `src_fmt` (vpd
  buffer type: 0x10 → 4:2:0, 0x11 4:2:0 SCE, 0x12 4:2:0 MB, 0x20 4:2:2,
  0x21 4:2:2 SCE, 0x22 4:2:2 MB, others 4:2:2), `src_bg_dim` (w << 16 |
  h) and `osg_par_1` (0xd00: [3:0] rotation 0/1 = 270°/2 = 90°), channel 0
  only. The buffer is `in_buf.buf[0]`; it must hold the picture (sizes
  rounded down: 4:2:2 `(w&~7)(h&~1)·2`, 4:2:0 `(w&~15)(h&~1)·3/2`, MB
  `(w&~15)(h&~15)·{2, 3/2}`, SCE `(w>>5)(h&~1)·48` and
  `⌈(w>>5)·3/2⌉(h&~1)·24`).
- Per channel (fd), user space sets graphic windows and mask/mosaic
  windows (up to `max_win`, 384 by default, 4 on the boards); per module,
  a 16-entry graphic palette and colour-key table (A, R, G, B ints) and a
  16-entry mask palette (Y0, Y1, Cb, Cr). A SET replaces the channel's
  whole set; enabled entries are checked (index < max_win; graphics: size
  and address non-zero, colour key entry ≤ 15) and one bad entry refuses
  the set.
- A job draws every enabled mask/mosaic window, then every enabled
  graphic, each in index order (a later entry with the same index wins).
  Masks: rectangle from corners 0 (top left) and 2 (bottom right), alpha
  0..255 → 0..7 (`≤32 → 0, ≤64 → 1, … >224 → 7`), colour from the mask
  palette, `line_hit_opt` → hollow, border 0..3; mosaics: block 8/16/32/64
  (else 8). Graphics: type → source format, alphas as given (0..7), colour
  key from the table entry `pal_sel`, the palette for palette types,
  rotation from the job if the target is MB (else none) with the
  rotation buffer (`max_pattern_width × max_pattern_height`, format
  `target_img_fmt`; the boards pass `max_pattern_width` twice and no
  height, so there is none and rotated graphics are not drawn).
- Alignment: x/y are offsets from the aligned edge: centred ignores the
  offset; right: x = W − w − x; bottom: y = H − h − y. For a rotated
  graphic the window turns first: w/h swap, a corner alignment becomes
  the corner the rotation takes it to (270°: TL→BL, TR→TL, BL→BR, BR→TR;
  90°: TL→TR, TR→BR, BL→TL, BR→BL) with x and y swapped, edge-centred and
  centred ones become explicit positions.
- The job's status: finished when every window was drawn (or there was
  nothing to draw), failed otherwise.

## /dev/kflow_osg ioctls

Magic `'K'`. Sizes are those of the 32-bit structures in
[`include/kflow_videoosg/osg_ioctl.h`](../include/kflow_videoosg/osg_ioctl.h).
In AArch64 (the vendor's AArch64 build, 3.0.5.000) the window list headers
are 16 bytes (0xC0104B02 / 03 / 66 / 67), graphic windows 72 bytes (an
8-byte `pa_addr` at 0x18), mask windows 56, and init is 0x40084BCB.

| Number | Name | Argument | |
|---|---|---|---|
| 0xC00C4B02 | `IOCTL_OSG_SET_MULTI_WINDOW` | `{fd, num, struct osg_window_info_t *}` (56-byte entries) | 1 ≤ num ≤ max_win |
| 0xC00C4B03 | `IOCTL_OSG_SET_MULTI_MASK` | `{fd, num, struct osg_mask_mosaic_win_t *}` (56-byte entries) | |
| 0xC1004B04 | `IOCTL_OSG_SET_GRAPH_PALETTE_TABLE` | 16 × {a, r, g, b} | |
| 0xC1004B05 | `IOCTL_OSG_SET_GRAPH_COLORKEY_TABLE` | 16 × {a, r, g, b} | |
| 0xC1004B06 | `IOCTL_OSG_SET_MASK_PALETTE_TABLE` | 16 × {y0, y1, cb, cr} | |
| 0xC00C4B66 | `IOCTL_OSG_GET_MULTI_WINDOW` | as SET; fills num entries | |
| 0xC00C4B67 | `IOCTL_OSG_GET_MULTI_MASK` | as SET | |
| 0xC1004B68..6A | `..._GET_..._TABLE` | as SET | |
| 0xC03C4BC9 | `IOCTL_OSG_GET_HW_SPEC_INFO` | 60 bytes: in op, target buffer type, rotation, mosaic y and block; out max sizes and alignments | |
| 0xC00C4BCA | `IOCTL_OSG_GET_HW_SPEC_ROT` | 12 bytes: in op, target type; out rotation supported | |
| 0x40044BCB | init | 16 bytes `{size = 16, chip, eng, minor}` (NA51103; the SDK had `IOCTL_OSG_INIT_DRIVER` = 1) | already done at load with `mod_init=1` |
| 0x00004BCC | uninit | none | |

Errors: `-EFAULT` (bad argument or refused set), `-EINVAL` (unknown
command). The stock `App` uses the palette tables, `SET_MULTI_WINDOW`,
`SET_MULTI_MASK` and `GET_HW_SPEC_INFO`.

Hardware limits (`GET_HW_SPEC_INFO`): targets up to 4096 × 4096, width/height
alignment 1/1 (raster), 32/1 (SCE), 16/16 (MB); sources up to 4096 × 4096,
x/y/w/h alignment 2/1/4/1 (4:2:2 raster and SCE), 2/1/4/2 (4:2:2 MB),
2/2/4/2 (4:2:0); mosaics as the strip widths above but 8×8 blocks 2048 on
SCE too. Rotation: graphics on MB targets only.

## In qemu-bench

`nvt-osg` (qemu-bench `ac86d36` and later; `ll-format 2`, `work=osg`)
stores the registers and runs a list written to 0x030 (bits 35:32 at
0x340) job by job: `0x8…` writes, `0x2…` runs the job programmed so far
and goes on, `0x3…` (the rotation pass) and the end command; GLB FIRE runs
one job from the registers. Done (0x070 bit 0) comes after 1 ms. On
raster targets (4:2:0 semi-planar, 4:2:2 packed) it draws masks with the
alpha steps and hollow borders above, graphics (qemu-bench branch
`novatek-wb-osg` and later) and mosaics:

- graphics: ARGB1555 takes the foreground alpha step where its A bit is
  set and the background step where it is clear; ARGB8888 and the 1/2/4-bit
  palette pictures (PAL0..15, the lowest bits of a byte first, each line
  rounded up to a byte) their own 8-bit alpha; the colour key (GLB bit 23,
  bit 2 with alpha) takes its pixels out, compared at the picture's
  precision; RGB to YCbCr through CST0..2 as the driver programs them
  (signed weights / 128, Cb and Cr + 128); a 4:2:0 / 4:2:2 target's chroma
  from each pair's even pixel, on the even line;
- mosaics: blocks of 8/16/32/64 from the window's top left corner, each
  its samples' rounded average inside the window (Y over its pixels, Cb
  and Cr over its chroma samples), at the foreground alpha step.

The masks follow kdrv_osg's programming exactly; the graphic's alpha and
chroma sampling, the palette bit order and the mosaic's averaging are the
model's reading of the registers, not checked against a board.
An SCE target is the plain picture (as the capture, VPE and encoder
models keep SCE pictures) and is drawn as raster. MB targets (qemu-bench
branch `novatek-engine-gaps` and later) are drawn in macroblock scan:
YUV420 MB as NA51068's JPEG encoder reads it (Y in 16x16 tiles of 256
bytes, CbCr in 16 x 8 tiles of 128, raster order), YUV422 MB as the
packed pairs of 16x16 pixels in tiles of 32 bytes x 16 rows (the model's
reading). A graphic with ROT_MODE 3 / 2 is drawn turned 90 degrees
clockwise / 270, GRA1's height wide at DSP0, through the rotation pass:
`0x3…` (or GLB [4] with FIRE) writes the graphic turned into the work
buffer at ROT (16x16 blocks of 256 pixels, raster order; a pixel 2 or 4
bytes, or its palette index in a byte, within what
`osg_drv_uti_cal_rot_buf_size` allocates) and the blend draws from it
(NA51068's driver runs the pass for every graphic on an MB target). The
tiling of 4:2:0 MB is exact to the JPEG encoder's; the 4:2:2 MB layout,
the two directions and the work buffer's layout are the model's.
`tests/osg_selftest` checks a mask and turned graphics on an MB target.
Errors, terminate and warning bits are
never raised, so the driver's reset path (and its 1 s timeout) cannot be
exercised there. Earlier builds applied only a list's first job and did
not run single fires.
