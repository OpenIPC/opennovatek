# NA51068 H.264 / H.265 decoder: what differs from NA51103

The decoder block of NT98321 / NT98323 is NA51103's (same window layout,
link-list format, H.264 core, H.265 AD / BIN stages; see
[../../na51103/docs/h26xdec.md](../../na51103/docs/h26xdec.md) and
[h26xdec-h265.md](../../na51103/docs/h26xdec-h265.md)). This page lists
what the NA51068 vendor module programs differently. Source: the vendor
`hdal/kdrv_videodec/h26xdec.ko` 0x00102b00 (AHB80N16T-LM-V2,
NBD80N32RA-KL; not stripped), read as a binary; 0x00102b02 (AHB80N04R-MH)
and 0x00102300 (AHB88N04R-LM) program the same registers. Field names from
the NT9832x SDK's GPL headers. Nothing here is verified on hardware.

## Device

| | |
|---|---|
| DT node | `h26xd@fcb00000`, `compatible = "nvt,h26xdec"`, no `clocks` |
| Window | 0x4000 bytes (NA51103: 0xa000) |
| Interrupt | SPI 27, level |
| Clocks | `clk_get(NULL, name)`: `h264d_mclk`, `h264d_aclk`, `h265d_mclk`, `h265d_aclk`, `h26xd_pclk` (NA51103: `h264d_pclk`) |

The 0x00102b02 build (AHB80N04R-MH, NT98321) also reads optional node
properties `h264d-clock-frequency` (400 MHz: parent `pll1`) and
`h265d-clock-frequency` (`clk_set_rate` of `h265d_mclk`'s parent). No
board tree has them; open_h26xdec does not read them.

## Initialisation (`imvq_init`)

`0x186c |= 2`, `0x0080 |= 0x300000`; `h26xd_hw_gate` into `0x1868` bit 2
and `0x0110` bit 2; wrap resets `0x0004 |= 0x10001` (poll bit 0 and
bit 16 clear), `0x1814 |= 1` (poll), `0x0004 |= 0x10`, `|= 0x100` (each
polled); `0x1814 |= 2`; `0x0004 |= 0x20222` (NA51103: `0x220222`);
`0x1808 = 0x11f` once (NA51103 writes `0x15f` in every H.264 list);
`0x0008` / `0x000c = 0x01010101`, `0x0010..0x0018 = 0x3302f` once.

## Lists and completion

- The list reset (`IMVQ_VDEC_LLReset`) writes `0x3000 = 1`, then `0`,
  without polling `0x3008`; `0x302c` is never written; firing is
  `0x3004 = list`, `0x3000 = 2`.
- **H.264**: the handler resets the list wrapper, reads the core's flags
  `0x103c` and writes them back; it never acknowledges `0x1848`, which
  `imvq_clk_enable` clears before each job. So the line follows
  `0x103c & 0x1038` (`0x1038 = 7`: done, BS-DMA end, error).
- **H.265**: only the BIN stage interrupts (`0x28dc = 1`, `0x20dc = 0`);
  AD and BIN status are taken by writing them back (`& 0x01530000`), BIN
  bit 16 is done, AD bit 22 or `0x211c != 0` an error.

## H.264 picture list (`LLD_H264DEC_TriggerBin`)

1. header; `0x1800 = 2`, `0x0000 = 0`, `0x103c = 0x1f`
2. `0x1814 = 0`, `0x1000 = 1` and wait, `0x1814 = 1` and wait, `0x1814 = 2`
3. `0x104c = 0`, `0x1050 = 0x8000`, `0x1054 = 3` (NA51103: `0x14000`, `0`, `3`),
   `0x1100 = 0x7fffffff`, `0x1038 = 7`
4. `0x1024`, `0x180c`, the reduced copy `0x1894..0x18a0`, `0x1004`,
   `0x100c`, `0x1010`, `0x1014`, `0x101c`, `0x1020`, `0x1008`, `0x1018`,
   `0x1028`, `0x102c`, `0x1030`, `0x1040`, `0x1044`, `0x1048`,
   `0x1068 = 1`, `0x10c8 = 0x2000` (NA51103: `0x800`),
   `0x10d0 = 0xffff0005`, `0x10d8 = 0xf` with `disable_mv_wo` (the
   vendor's default: no co-located write-out, `0x1048` 0), `7` without
   (open_h26xdec: for channels with B pictures);
   NA51103: `0xb` / `3`
5. step 2 again, `0x1000 = 2`, end

No `0x1808`, no `0x1104`. Tables (reference frame table, list block,
scaling matrix, bitstream descriptor of 0x40000-byte chunks) as NA51103.

**Reduced copy** (`0x1894`): bit 0 on, bit 1 a quarter of the height
(else a half), bit 2 a quarter of the width; Y `0x1898`, UV `0x189c` (Y +
16-aligned copy height x line offset), line offset `0x18a0`. kflow's
ratios: 2 (1/2), 4 (1/4), 8 (w/2, h/4), 16 (w/4, h/2). NA51103's
encoding (scale code in [11:8], 5/8 and 3/4, compression) does not exist.

## H.265 (the vendor's default flow)

The vendor decodes a picture without tiles with AD and BIN started
together (the AD -> BIN FIFO), which is NA51103's non-default
`h265_fifo_mode`; only a picture with tiles uses the CABAC buffer from
user space (`VDODEC_IOCTL_SET_H265D_CABAC_BUF`), in sequence as NA51103.
Image words that differ from NA51103's:

| Word | NA51068 |
|---|---|
| `0x010` | bit 30 = no tiles (FIFO), bit 31 = 1 |
| `0x01c..0x044` | 9-bit column boundaries, no bit-9 fields; no `0x140/0x144` (AD), `0x208..0x210`, `0x1e0` |
| `0x08c` AD / `0x0e0` BIN | `0x7fffffff` |
| `0x094` BIN, `0x104` AD | the AD -> BIN command area, `(H64/16) * 80 + 4` bytes, in a driver work buffer |
| `0x0a0`, `0x110`, `0x0c8` | work areas: `(W64/16)*(H64/16)*4` bytes, a quarter of `W64*H64/256` bytes, and a "frame QP" area after the list block (contents unknown) |
| `0x0cc` AD | 0 |
| `0x0d8` / `0x0e0` AD | tiles: the CABAC buffer (128-aligned) and its size; else `0` / `0xffffffff` |
| `0x0dc` | AD 0, BIN 1 |
| `0x124..0x12c`, `0x140..0x14c` BIN | 0 (no line cache) |
| `0x130` / `0x134` BIN | `0x14000` / `0x16000` (NA51103: `0x19000` / `0x1b800`) |
| `0x1d0` | bit 0 on, bit 16 a quarter of the width, bit 17 of the height |
| `0x120` [30:29] | the copy's code: ratio 2 -> 1, 4 -> 2, 8 -> 0, 16 -> 3 |

The bitstream table starts at the access unit's start (not at its first
slice) in 512 KiB entries, its length in `0x0ec`. Tiles: at most 10
columns and 11 rows.

List, no tiles: `0x0000 = 0x300000`, `0x1800 = 0`, `0x2800` and `0x2000 =
0x01530000`, `0x2130 = 0x2a04 = 0x30080`; AD words `0x004..0x094`, `0x0a0`,
`0x0c8..0x0e0`, `0x0ec`, `0x0f4..0x0fc`, `0x104`, `0x110`, `0x114`,
`0x120..0x12c`; BIN words `0x004..0x0d4`, `0x0dc`, `0x0e0`, `0x0f4..0x0fc`,
`0x104..0x114`, `0x120..0x150`, `0x1d0..0x1dc`, `0x1fc`, `0x200`; `0x1c` /
`0x20` the MC cache word, `0x10` / `0x14 = 0x3302f`; BIN reset and wait,
AD reset and wait, `0x2000 = 0xe`, `0x2800 = 6`. With tiles AD runs first
(`0x2000 = 1`, wait, `0xe`, job header, its bin length read into slot 0)
and BIN takes it (`0x28ec` from slot 0).

Not known: the contents of the three work areas and the frame-QP area's
size (open_h26xdec gives it `W64*H64/64` bytes); `0x008` bit 28; whether
the hardware needs the in-list resets for a one-picture list.

## What qemu-bench models

`nvt-h26xdec` with `na51068=on` (machines `nt98321`, `nt98323`, at
0xFCB00000 / SPI 27): the 16 KiB window, the H.264 interrupt from
`0x103c & 0x1038`, the H.265 one through `0x28dc`, the bitstream table
from the access unit's start bounded by `0x20ec`, both reduced-copy
encodings and 16x2 H.265 output (which its VPE321 reads as source type
6). As on NA51103 it decodes with libavcodec what the descriptor points
at and checks the register image against the access unit (NA51068's
H.265 words: 9-bit column boundaries, no bit-9 rows; `0x010` [31:30]
not looked at): parameter words, POCs, reference tables and lists and
scaling matrices are checked as well as lists, buffers, strides,
interrupts and copies.
