# NA51068 JPEG codec (`jpg@fac00000`, `"nvt,nvt_jpg"`)

NA51068's JPEG engine is not NA51103's (Novatek's own JPEG IP,
[../../na51103/docs/jpeg.md](../../na51103/docs/jpeg.md)) but a Faraday
**FTMCP100** media coprocessor in its JPEG mode, run by a sequencer
(`vg_boot.sh` calls DDR arbiter channel 0 "MCP100"). Sources:

- the NT9832x SDK v1.02.024's GPL header
  `code/hdal/drivers/k_driver/source/kdrv_videojpeg/include/jpeg_reg.h`
  (register names and fields used below);
- every register access of the vendor `hdal/kdrv_videojpeg/kdrv_jpg.ko`
  1.00.022 (AHB80N16T-LM-V2, NBD80N32RA-KL; AHB80N04R-MH and AHB88N04R-LM
  carry other builds of the same module) in the paths open_kdrv_jpg uses,
  read in the binary (offsets, values, order);
- qemu-bench's model (`hw/misc/nvt-media.c`, `"jpg68"`), which encodes for
  real.

## Device tree, clock

    jpg@fac00000 {
        compatible = "nvt,nvt_jpg";
        reg = <0xfac00000 0x100000>;
        interrupts = <0 26 4>;
    };

Clock `clk_get(dev, "fac00000.jpg")` (`na51068-clk.c`, 300 MHz), re-parented
to a PLL at probe, prepared once, enabled for each frame and disabled after
it while `/proc/kdrv_jpg/swgating` is 1 (default). The first open also sets
bits 2 and 4 of the word at physical `0xFE620000` (`jpeg_open`; the block
is not identified). The vendor creates `/dev/nvt_jpg0` (a test ioctl
interface) and `/proc/kdrv_jpg/{swgating,utilization,cmd,help}`.

## The window

| Offset | What |
|---|---|
| 0x10000.. | SRAM ("local memory") |
| 0x10500 + 0x10 n | the local DMA's command chain: 3 commands of 4 words (source address, then 3 control words) |
| 0x17C00 / 0x17D00 | quantisation tables, luma / chroma: 64 words |
| 0x18000 / 0x18400 | encoder Huffman AC tables, luma / chroma: 256 words |
| 0x18800 / 0x18C00 | encoder Huffman DC tables: 15 words |
| 0x20000.. | the codec (`REG_OFFSET`) |
| 0x20400.. | its DMA (`DMA_OFFSET`) |

### Registers (`0x20000` + offset)

| Off | Name | Use |
|---|---|---|
| 0x08 | MCUBR | [3:0] blocks a MCU (decode) |
| 0x1C | MCCTL | encode 0x01000202 (`encode_mode`, `jpeg_mod`, `intra_block`), decode 0x202 |
| 0x2C | MCUTIR | blocks' components and tables: 0xDD000900 for 4:2:0 (Y Y Y Y Cb Cr) |
| 0x30 / 0x34 / 0x38 | PYDCR / PUVDCR / DAZR | previous DCs, zig-zag / quant addresses: 0 at a frame's start |
| 0x44 | VADR | 0x10C00 (encode), 0xD00 (decode) |
| 0x4C / 0x50 | VLC value / length | "put bits": writing the length n appends the low n bits of 0x4C to the bitstream (`jpeg_put_bits`); decode writes 8s to skip the header |
| 0x5C | VLDCTL | 0x20 (stop), then 0x50 encode / 0x58 decode (start, endian) |
| 0x74 | VLDSTS | decode polls bits 0 and 11 (VLD done, ABF ready) after its set-up |
| 0x78 | ABADR | the bitstream's physical address; bit 0 set for encode (`abf_write`) |
| 0x94 | INTMASK | [14:9] interrupt enables (the SDK calls them masks) |
| 0x98 | INTSTS | [30:25] frame done, FFD7, sysbuf full (the bitstream buffer), sysbuf empty, VLD error, H2X idle; write 1 to clear |
| 0xA0 | SEQCTL | bit 1 starts the sequencer (bit 0 stop, 2 insert FFD7, 3 flush) |
| 0xA4 | FRAMEINFO1 | MCU columns - 1 [12:0], rows - 1 [25:13], format [28:26], MB scan 29, rotation [31:30]; encode ORs 0x38000000 |
| 0xA8 | FRAMEINFO2 | restart interval [15:0], interleave 16, DPCM 17, gray 18 |
| 0xAC | FRAMEINFO3 | bytes coded: 0 at the start, the scan's length (with EOI) at frame done |
| 0xB4 / 0xB8 / 0xBC | gray U / V base, size | decode, gray pictures |
| 0x408 | BLKWIDTH | 0 (encode) |
| 0x40C | DMA CTRL | bit 27: DMA reset (`jpeg_reset`, after an error) |
| 0x414 | DMA STATUS | 1 written at an encode's set-up (clears the done flag) |
| 0x430 | SYSBUFSIZE | the bitstream buffer's size (decode: 0xFF00000) |
| 0x434 / 0x438 / 0x43C | FRAMEINFO4/5/6 | Y / U / V row offsets; encode: the width, 8, 8 |

## Tables

**Quantisation** (`jpeg_add_quant_table`, `jpeg_set_Qtablenc`): a word per
coefficient, Q in [7:0] and `65536 / Q + 1` in [24:8] (the reciprocal the
quantiser multiplies by). The words go column by column -- word
`8 * col + row` holds the coefficient at (row, col) -- and row by row when
the engine rotates (it reads the picture transposed). Q from the quality
the IJG way (5000 / q below 50, 200 - 2q from 50, (std * f + 50) / 100
clamped to 1..255), from the Annex K tables.

**Huffman, encode** (`dchuftbl0/1`, `achuftbl0/1`, `jpeg_set_HuffmanEnc`):
one word per symbol -- DC at its size (0..11), AC at `run * 16 + size` --
holding the code shifted left by `5 + size` with `code length + size` in
[4:0] (the engine ORs the magnitude bits into the gap); 0 where the
symbol has no code. The vendor loads only the Annex K tables. Examples
(luma): DC size 1 → 0x84, AC EOB → 0x144, AC 0/1 → 0x3, ZRL → 0xFF2B.

## Encode (`jpeg_trigger`, open `j68_enc_program`)

1. Quantisation tables into 0x17C00 / 0x17D00.
2. The bitstream: MCCTL 0x1000202, VLDCTL 0x20, PYDCR / PUVDCR / DAZR 0,
   VADR 0x10C00, VLC value / length 0, ABADR = buffer | 1, VLDCTL 0x50,
   SYSBUFSIZE = buffer size, DMA STATUS 1, BLKWIDTH 0.
3. The JPEG header, a byte at a time through the VLC (value, then length
   8): SOI, DQT (both tables, zig-zag), SOF0 (the coded size: transposed
   when rotating), DHT (the four Annex K tables), DRI when a restart
   interval is set, SOS. The vendor's is a 589-byte template (595 with
   DRI), no APP0; the engine's scan follows it directly in the buffer.
4. Huffman tables into 0x18000.. .
5. The source through the local DMA's chain: command 0 Y, command 1 CbCr,
   command 2 unused -- YUV420 MB, the only source format NA51068's
   kflow_videoenc.ko takes for JPEG (`0x12`, "JPEGENC only supports
   KDRV_JPEGYUV_FORMAT_420"; `in_fmt` 2): NV12 with the luma in 16x16
   tiles (the chain's 256-byte blocks) and the CbCr in 16x8 tiles (128),
   raster order, read in MB scan (FRAMEINFO1 bit 29); control words 0xA000 / 0 / 0x14A01040,
   0xA080 / 0 / 0x802020, 0xA080 / 0 / 0. (`jpeg_set_localmemenc` mode 3:
   the vendor first writes the decode-mode chain, then these.)
6. FRAMEINFO2 restart interval; INTMASK frame done | sysbuf full | sysbuf
   empty (0x1A00).
7. FRAMEINFO5 / 6 = 8, FRAMEINFO4 = the Y row offset (the vendor: the
   picture's width).
8. FRAMEINFO1 = coded MCU columns - 1 | rows - 1 << 13 | 0x38000000 |
   rotation << 30 (rotation_type 1, 90° counter-clockwise: 3; 2, 90°
   clockwise: 2; else 0); FRAMEINFO3 0; MCUTIR 0xDD000900; SEQCTL 2.

Interrupt (`jpeg_isr`): pending = (INTMASK >> 9) & (INTSTS >> 25); then
INTMASK = 0, INTSTS written back. The JPEG is the header plus FRAMEINFO3
bytes. FFD7, buffer full / empty and VLD errors fail the frame and reset
the DMA (0x40C bit 27).

## Decode (vendor `jpeg_trigger`, open `j68_dec_program`)

The vendor parses the header in software (`jpg_parse_header`); baseline
4:2:0 and gray pictures go to the engine, everything else (parse results
0xC005 / 0xC1CF) to the IJG library linked into kdrv_jpg.ko. Checked by
running the vendor's kdrv_jpg.ko on qemu-bench's nt98323 on a 64x48 JPEG
with the Annex K tables and reading the window back: open_kdrv_jpg writes
the same words, and both decode through the model to the same pixels.

Sequence for 4:2:0, W x H the picture's size rounded up to 16:

1. The bitstream (`jpeg_set_ABF`): VLDCTL 0x20, VADR 0xD00, ABADR = the
   JPEG's physical address (word aligned, bit 0 clear), MCCTL 0x202,
   VLDCTL 0x58, poll VLDSTS for bits 0 and 11, SYSBUFSIZE 0xFF00000, then
   a VLC length write of 8 for every header byte up to the scan (the
   engine skips them).
2. Huffman (`jpeg_make_d_derived_tbl`, `huft_build`,
   `ftmcp100_store_multilevel_huffman_table`): multi-level lookup tables,
   AC luma at 0x18000, AC chroma at 0x18800 (1024 entries each), DC luma
   at 0x19000, DC chroma at 0x19100 (128 each); MCUBR 6; VLDLUTR = root
   bits - 1 of DC0 [2:0], AC0 [6:4], DC1 [10:8], AC1 [14:12].
3. Quantisation (`jpeg_set_Qtabl`): plain Q values, column by column
   (word `8 * col + row`), luma at 0x17C00, chroma at 0x17D00.
4. FRAMEINFO2 the restart interval; INTMASK all six (0x7E00).
5. The output through the local DMA (`jpeg_set_localmem` mode 2):
   command 0 Y (`Y | 2`; 0x8F12A000, ((W - 12) * 16 & 0xFFFC0) |
   0xF200002, 0x14BD0040), command 1 CbCr (`C | 2`; 0x8011A080, ((W - 4) *
   16 & 0xFFFC0) | 0xF200001, 0x14BD0010), command 2 (`(C & ~0xF) | 10`;
   0x8011A0A0, as command 1, 0x109D0010); C = Y + W * H.
6. FRAMEINFO5 / 6 = W * 7 + 16, FRAMEINFO4 = W * 15 + 16
   (`jpeg_set_frameinfo`).
7. MCUBR 6, the gray bit (FRAMEINFO2 18) clear, MCUTIR 0xDD000900,
   FRAMEINFO1 = W / 16 - 1 | (H / 16 - 1) << 13, SEQCTL 2 (`jpeg_set_SEQ`).

Done: frame done in INTSTS; the output is NV12, stride W, CbCr after H
rows; the result's yuv_fmt is 8. Errors (VLD error, FFD7, buffer empty)
fail the picture (the vendor) or send it to the software decoder (open).

Gray (one component) uses mode 0: MCUBR 1, 8x8 MCUs, FRAMEINFO2's gray
bit, the GRAY U / V registers, other DMA commands; open_kdrv_jpg decodes
gray pictures in software.

### The Huffman tables

The vendor builds them with zlib 1.1's `huft_build`, made MSB-first: a
root table indexed by the stream's next `R` bits (R = 8 for AC, 6 for DC,
raised to the shortest code, lowered to the longest), and for prefixes of
longer codes subtables, allocated after the root in code order, each
aligned to its size, its size zlib's choice (the smallest the remaining
codes fill, up to R bits) -- for the Annex K tables 768 entries for each
AC table, 72 and 96 for DC. An entry is 16 bits, two to a word, the even
entry in [31:16]:

| Bits | |
|---|---|
| 15 | 1: a pointer to a subtable |
| 14 | 1: a valid entry (0: no code starts this way) |
| 13:11 | n - 1: a leaf consumes n more bits; a pointer's subtable is indexed by n bits |
| 9:0 | a leaf's symbol; a pointer's first entry (entries from the table's base) |

A leaf is repeated over the entries its unused low bits select.
