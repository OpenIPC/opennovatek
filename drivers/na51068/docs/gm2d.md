# 2D graphics: GM2D and SSCA (/dev/gm2d)

NA51068's two 2D engines and how the vendor's user library drives them,
as `open_gm2d` serves them.

Sources, cited per fact below:

- **[H]** the NT9832x SDK v1.02.024's GPL headers:
  `k_driver/include/kdrv_gfx2d/gm2d_if.h` and `kdrv_gfx2d_lmt.h`,
  `k_driver/source/kdrv_gfx2d/gm2d_driver.h`, `ssca_driver.h`,
  `u_driver/source/2d_lib/ft2driver_gm2d.h`, `ssca_reg.h`,
  `u_driver/include/2d_lib/gm2d_gfx.h`.
- **[V]** the vendor's `gm2d.ko` 1.03.22 (the boards' build; the SDK's
  `gm2d_driver.o` / `ssca_driver.o` have its symbols): mmap, ioctl,
  interrupt, reset, clock and /proc handlers.
- **[L]** command lists recorded from the SDK's `libgm2d.a` 1.03.21 (the
  library Sofia links statically): a test program linked with it and with
  `open`/`mmap`/`ioctl` stubbed ran 146 operations (fill, outline, line
  and pixel in ARGB1555 / ARGB8888 / UYVY; copy, crop, scale, crop+scale
  for every format pair; the five rotations; SSCA scale and format
  transfer for all 36 format pairs; two-stripe 1080p jobs) and printed
  each list.
- **[DT]** the boards' trees: `gm2d@faa00000` (`"nvt,gm2d"`, size
  0x2000, SPI 22, clock `faa00000.gm2d`), `ssca@fd500000` (`"nvt,ssca"`,
  size 0x100, SPI 28, clock `fd500000.ssca`).

## Model of operation

```
user (libgm2d)        mmap(/dev/gm2d, 0x6000): shared buffer + GM2D registers
                      GET_2D_LIB_LOCK(2); write (reg, value) pairs into
                      cbuffer[sw_buffer], sw_ready = words; START_BLOCK(0);
                      REL_2D_LIB_LOCK(2)
gm2d.ko               sw_ready = 0, sw_buffer ^= 1; INTERRUPT = 2,
                      CMDADDR = phys of the buffer, CMDSIZE = words; sleep
GM2D                  runs the list (its own and the SSCA's registers);
                      interrupt
gm2d.ko ISR           read STATUS, INTERRUPT = 2, hw_running = 0, wake
```

The kernel never looks into the list **[V]**: the library programs both
engines. The SSCA is programmed through the GM2D's list only; its own
interrupt stays disabled (INTEN 0 in every list **[L]**).

## /dev/gm2d **[H][V]**

Misc device `gm2d`. Every ioctl is `_IOW('T', nr, unsigned int)` and takes
its argument by value (a pointer for the two HW_INFO calls).

| Nr | Name | Vendor behaviour |
|---|---|---|
| 1 | `GM2D_CHECK_IDLE` (chip) | `num_waits++`; 0 if STATUS [13:0] is 0, else -1 |
| 3 | `GM2D_START_BLOCK` (chip) | below |
| 5 | `GM2D_RESET` (chip) | clock off / 10 ms / on until STATUS is 0 (10 tries), then the SSCA's reset; `hw_running = 0` |
| 7 | `GM2D_PRINT_PHY` | prints a physical address; 0 |
| 10 | `GM2D_SET_BILINEAR_BUFFER` | 0 ("no longer supported") |
| 15 | `GM2D_GET_HW_INFO` | 68 bytes, the GM2D's 13 fields set |
| 16 | `SSCA_GET_HW_INFO` | 68 bytes, the SSCA's fields (16..66) set |
| 17, 20 | `SSCA_SET_HW_CLK`, `SSCA_DIS_HW_CLK` | the SSCA clock on / off (below); 0 |
| 18, 19 | `GM2D_GET/REL_2D_LIB_LOCK` | 1: the list lock, 2: the fire lock (semaphores); other values -1 |
| 21 | `SSCA_GET_CLK_GATING` | `gating_en == 1` |
| 9, 11, 12, others | | -EINVAL |

`GM2D_START_BLOCK`: under a mutex, for chip 0: `n = sw_ready`; 0 →
-EINVAL (both buffers dumped); else `sw_ready = 0`, `sw_buffer = 1 -
sw_buffer`; odd `n` → -1; `hw_running = 1`, `num_starts++`; the list is
the buffer the user filled (the old `sw_buffer`); INTERRUPT = 2, CMDADDR,
CMDSIZE = n; wait for the interrupt (the vendor: 3000 jiffies, 30 s at
HZ=100); a timeout dumps the list, resets and returns -1.

mmap: offset / 0x6000 is the chip (0..3; 1..3 are PCIe companion chips,
"EP ... inactive", -EINVAL), the length must be 0x6000: 0x5000 of the
shared buffer then the first 4 KiB of the GM2D's registers, uncached.

```
struct gm2d_shared {                 /* at the start of the mapping */
	u32 cbuffer[2][2048];        /* 0x0000, 0x2000 */
	u32 hw_running;              /* 0x4000 */
	u32 sw_buffer;               /* 0x4004 the buffer the user prepares */
	u32 sw_ready;                /* 0x4008 its words */
	u32 sw_preparing, num_starts, num_interrupts, num_waits;
	u32 sw_now;                  /* a user pointer */
	u32 chip;                    /* 0x4020 */
};
```

Hardware information **[V]** (`kdrv_gfx2d_get_hw_info`,
`kdrv_ssca_get_hw_info`, also exported; values as `kdrv_gfx2d_lmt.h`):
GM2D width align 2, line offset 4, address 4, rotations, mirrors and
ARGB1555 / ARGB8888 / YUV422 sources, ARGB destinations supported; SSCA
4..4096 each side, YUV widths 2, 4:2:0 heights 2, line offsets 2 (4:2:2),
1 (4:2:0, Y8), 4 (ARGB8888), 2 (ARGB1555), address 1, every format in
and out.

## /proc **[V]**

- `/proc/gm2d/share_buf`: version, the shared structure's fields and the
  two buffers' addresses.
- `/proc/gm2d/dm_buf_flag`: reads `g_dump_dbg_flag =<n>`; a number written
  sets `nvt_gm2d_debug_level` (7 at most; bit 0 dumps every list).
- `/proc/ssca/gating_en`: `ssca_auto_gating_en = <n>`; 0 or 1 written
  (above 1 is 1). The boards' `vg_boot.sh` writes 0.

## SSCA clock **[V]**

The clock is prepared at load and enabled only by `SSCA_SET_HW_CLK`, and
only while the GM2D's STATUS is 0 (a list may be feeding it);
`SSCA_DIS_HW_CLK` turns it off only while the SSCA's CTRL is 0. The reset
pulses bit 0 of 0x09C and cycles the clock until CTRL reads 0; with
`gating_en` 1 the clock is turned off afterwards.

## The command list **[L]**

Pairs of 32-bit words (register, value), at most 2048 words per buffer.

| Register word | |
|---|---|
| [12:0] < 0x1000 | a GM2D register |
| [12:0] = 0x1000 + n | the SSCA's register n |
| [31] | wait for the GM2D; with DRAW_CMD / BLIT_CMD, the operation runs |
| [30] | wait for the SSCA |
| 0x080 | no register: (0x80000080, 0) opens an operation, (0xC0000080, 0) closes it, (0x40000080, 0) brackets an SSCA job |

A fill as libgm2d writes it:

```
80000080 00000000   wait
00000008 10000000   TARGET_BAR
0000000c 00000080   TARGET_STRIDE (64 x 2 bytes)
00000010 00200040   TARGET_RESOLXY 64 x 32
00000000 80000005   TARGET_MODE ARGB1555
00000018 00000000   CLIPMIN
0000001c 00200040   CLIPMAX
0000002c 12345678   DRAW_COLOR
00000004 00010002   TARGET_BLEND src ONE, dst ZERO
00000024 00020004   DRAW_STARTXY (4, 2)
00000028 00090013   DRAW_ENDXY (19, 9)
80000020 00000002   DRAW_CMD fill
c0000080 00000000   wait for both
```

## GM2D registers **[H]**, meanings **[L]**

| Offset | | |
|---|---|---|
| 0x00 TARGET_MODE | [31] set, [3:0] format | 0 RGBX8888, 1 RGBA8888, 2 XRGB8888, 3 ARGB8888, 4 RGB565, 5 ARGB1555, 6 RGBA4444, 7..12 the 8-bit and 1-bit formats (RGBA0800, RGBA0008, L8, RGBA3320, LUT8, BW1), 13 UYVY |
| 0x04 TARGET_BLEND | [31:16] destination, [15:0] source factor | DirectFB's: 1 zero, 2 one, 3 src colour, 4 1-src colour, 5 src alpha, 6 1-src alpha, 7 dst alpha, 8 1-dst alpha, 9 dst colour, 10 1-dst colour; libgm2d writes 0x00010002 (copy) |
| 0x08 / 0x0C / 0x10 | target address / stride (bytes) / [31:16] height [15:0] width | |
| 0x14 | destination colour key | |
| 0x18 / 0x1C | clip min / max (exclusive), y << 16 \| x | |
| 0x20 DRAW_CMD | 1 line, 2 filled rectangle, 3 pixel | an outline is four lines (two nested for the 2-pixel outline libgm2d draws) |
| 0x24 / 0x28 | start / end, y << 16 \| x, inclusive | |
| 0x2C | colour | RGBA: R [31:24], G [23:16], B [15:8], A [7:0]. The SDK's libhdal / libgm2d writes the HDAL's ARGB8888 colour rotated left by 8 (0x80123456 -> 0x12345680 in its recorded lists); qemu-bench's gm2d model reads it so. tools/gm2d.c takes ARGB and writes it the same way |
| 0x30 BLIT_CMD | [3:0] source format, [22:20] rotation, [24:23] / [26:25] horizontal / vertical scaling (1 up, 2 down) | rotations: 1 libgm2d's DEG090, 2 DEG180, 3 DEG270, 4 left-right mirror, 5 upside down |
| 0x34 / 0x38 / 0x3C | source address (crop: + y \* stride + x \* bpp) / [31:16] height [15:0] width / stride | |
| 0x40 / 0x44 | source colour key / foreground colour | |
| 0x48 | [31:16] y, [15:0] x where source pixel (0,0) lands (libgm2d moves it with the rotation) | rotation: 90 bottom left, 180 bottom right, 270 top right, left-right mirror top right, upside down bottom left of the destination box |
| 0x4C | scaled: destination [31:16] height [15:0] width | |
| 0x50 / 0x54 | vertical / horizontal step, source / destination << 14 | |
| 0x58 / 0x5C | shader base / control (unused) | |
| 0xEC | ID 0x20190903 | |
| 0xF0 / 0xF4 | list address / words (the write starts it) | |
| 0xF8 | interrupt; the driver writes 2 before a list and in the handler | |
| 0xFC | status: [13:0] busy units, [14] command filter error | |
| 0x144 | YUV swap: libgm2d writes 0x30000 for UYVY to UYVY, else 0 | |

Probe also writes 0x14 to the control words of two AXI bridges,
0xFE660000 and 0xFE680000 (`H2X_PRELOAD_*` in `gm2d_driver.h`) **[V]**.

## SSCA registers

The layout up to 0x094 is `ssca_reg.h` **[H]**, the same IP as NA51103's
SSCA (`../../na51103/docs/gfx2d.md` has the table) without the address
high bits, the UV address registers and the link list (0x098..0x0AC);
0x09C bit 0 is the reset pulse **[V]**. 4:2:0 UV planes are not given to
the engine: they follow their Y planes (NA51068 has no register for them;
the model takes Y address + line offset × height). Formats as NA51103's
(0 Y8, 2 UYVY, 5 / 6 4:2:0 UV / VU, 7 ARGB8888, 8 ARGB1555). libgm2d's
writes **[L]**:

- CFG 0x004 = 0x3FF0_1000 | out << 4 | in (ARGB1555 alpha 0xFF, UV op
  modes, scaling on); 0x3FF0_0000 | ... for a format transfer;
- 0x01C the whole picture's width, 0x020 the stripe's, 0x024 (stripe
  size / overlap) 0;
- 0x034 / 0x038: up / down bits, down rate, factor: the step is (in − 1)
  / (out − 1), rate = its integer part − 1, factor its fraction × 65536
  (640 → 320: rate 1, factor 0x00CD);
- a picture wider than 1024 is several jobs in one list,
  each a stripe with its own input and output offsets and 0x030 initial
  phase.

The SSCA's register values other than the sizes, addresses and scaling
(filter taps, weights, clamps) are libgm2d's; `tools/gm2d.c` writes the
2:1 values libgm2d writes.

## Comparison with the vendor module

Both run under qemu-bench `nt98323` with the same programs (`tools/gm2d`
90 checks, and the SDK's `libgm2d` driving fills, rotation, copy and SSCA
Y8 / two-stripe NV12 scaling, 15 checks): the same results, and the same
register accesses (bridges, list starts, acknowledges), except that the
open module skips the SSCA status reads when the clock is already in the
state asked for.
