# NA51103 JPEG codec (`jpeg@f0320000`, `"nvt,kdrv_jpg"`)

The baseline JPEG encoder/decoder engine of NT98331/NT98332, driven by the
vendor's `hdal/kdrv_videojpeg/kdrv_jpg.ko` (version 0.3.47.1) and by
[`open_kdrv_jpg`](../kdrv_jpg/). Sources of this description:

- the register layout of NA51089's `kdrv_videocodec/jpeg/include/jpeg_reg.h`
  (nt9856x SDK) and the register layer of NS02501 / NT98533's GPL
  `kdrv_builtin/nvt_jpg/nvt_jpeg.c`, which NA51103's engine follows;
- every register access of the vendor `kdrv_jpg.ko` that the open driver
  makes, checked in the binary (offsets, masks, values, order);
- qemu-bench's model (`hw/misc/nvt-media.c`, "jpg"), which encodes for real.

## Device tree, clocks, reset

    jpeg@f0320000 {
        compatible = "nvt,kdrv_jpg";
        reg = <0xf0320000 0x3000>;
        interrupts = <GIC_SPI 17 IRQ_TYPE_LEVEL_HIGH>;
        clocks = <...>, <...>;
        clock-names = "f0320000.jpeg", "jpeg_pclk";
        device-id = <0>;            /* 1 would be a PCIe endpoint's engine */
    };

One engine per chip. Clocks: the engine clock (named after the device,
`f0320000.jpeg`; the vendor re-parents it to `fix480m`) and the APB clock
`jpeg_pclk`. The vendor prepares both at probe and, with `gating_en=1`
(default), enables them around each job. Clock rate: `jpeg_set_config(1,
MHz)` takes 320, anything else becomes 240. Reset: the vendor's hardware
reset (after a timeout) is a DMA abort (CTRL bit 4, poll for abort / DMA
idle up to 10 ms), then disabling, unpreparing, re-preparing and enabling
the engine clock (the clock gate resets the block) and 50 ms of sleep. A
software reset (CTRL bit 3) precedes every frame.

## Registers

Offsets from 0xF0320000; bits not listed are reserved.

| Off | Name | Bits |
|---|---|---|
| 0x00 | CTRL | 0 ACT (write 1: start; reads 1 while busy), 3 SRST (software reset, self-clearing), 4 DMA_ABORT, 5 DMA_IDLE (RO) |
| 0x04 | CFG | 0 DEC (0 encode, 1 decode), 1 RSTR_EN, 2 RSTR_SYNC, 8 SLICE_EN, 9 SLICE_ADR_RENEW, 14 COMP3 (3 components), 15 UV2 (2 U / 2 V blocks per MCU), 17:16 Y blocks (0: 1, 1: 2, 3: 4), 18 MCU vertical, 19 SRC_UV_SWAP, 20 FLUSH_EOF (append EOI), 24 FMT_TRANS (4:2:0 source to 4:2:2 stream), 25 NEW_DMA (new image DMA; set with 4:2:0, uv swap, rotation, padding, source decompression), 27:26 ROT, 28 ERR_DETECT, 29 SDE_EN (source decompression), 31 DC_OUT_UVPACK |
| 0x0C | RSTR | 15:0 restart interval - 1 (MCUs) |
| 0x10 | LUT | 9:0 table address, 15:12 table select (1 quantisation, 2 decode mincode, 4 decode base index, 8 Huffman), 16 auto-increment, 20 table access enable |
| 0x14 | LUT_DATA | table data port |
| 0x18 | INT_EN | 0 frame end, 1 slice done, 2 decode error, 3 bitstream buffer end, 4 decompression error, 5 abort done |
| 0x1C | INT_STA | same bits, write 1 to clear |
| 0x20 | SCALE | decode: 1 scale enable, 3:2 ratio, 4 DC output enable, 9:8 / 13:12 DC output H/V |
| 0x24 | SLICE | 12:0 slice MCU rows, 31 go |
| 0x28 | DATA_SIZE | 12:0 MCU columns - 1, 28:16 MCU rows - 1 |
| 0x2C | MCU | 25:0 MCU count - 1 |
| 0x30 | PAD | 3:0 right padding, 19:16 bottom padding (pixels to the next MCU) |
| 0x3C | BS | 5 bitstream output enable, 8 DMA burst 64 words |
| 0x40 | BS_STADR | bitstream DMA start (word aligned) |
| 0x44 | BS_BUFLEN | 24:0 buffer length (vendor: 256 .. 0x1FFFFFF) |
| 0x48 | BS_CURADR | current bitstream address (RO) |
| 0x4C | BS_CODECLEN | encode: bytes written incl. EOI (valid when idle); decode: bits |
| 0x50 | VERSION | |
| 0x54 / 0x58 | Y_STADR / UV_STADR | image (source or destination) Y / interleaved CbCr |
| 0x60 / 0x64 | Y_LOFS / UV_LOFS | 16:0 line offset - 1 (bytes, multiple of 4, <= 131068) |
| 0x6C..0x7C | DC_* | decode DC output addresses / line offsets |
| 0x84 | CROP_ST | decode crop: 12:0 x MCU, 28:16 y MCU, 31 enable (encode clears it) |
| 0x88 | CROP_SIZE | 12:0 / 28:16 |
| 0x8C..0xA4 | RHO_1_8 .. RHO_8 | 7 counters: the frame's zero coefficients had it been quantised at QF/8, /4, /2, 1, 2, 4, 8 x (bit-rate prediction) |
| 0xA8 | CYCLE_CNT | |
| 0xAC | ERR_STS | decode: 0 EOI missing, 4 filled byte, 8 stuffed byte |
| 0xB4 / 0xB8 | CHECKSUM_BS / _YUV | |
| 0xC4 | BS_ADDR_H | the vendor writes 0x100 with every bitstream address (meaning unknown) |
| 0xC8 / 0xCC | Y / UV address bits 35:32 | the vendor writes 0 |
| 0x1000.. | OSG | on-screen graphics (4 layers / windows, palette, colour space); not used by the open driver |
| 0x2000.. | YCC | source decompression (SDE) and decode Q tables at 0x2010.. |

## Encode sequence (vendor `jpeg_enc_trigger`, open `jpg_enc_program`)

1. Quantisation tables: LUT = access (bit 20); LUT = access | auto-inc |
   select 1 | address 0; 16 words of luma then 16 of chroma to LUT_DATA,
   four 8-bit entries a word, little endian, **zig-zag order, plain Q
   values** (a 0 entry is refused); LUT = access; LUT = 0.
2. Format: CFG bits 18:15 cleared, Y blocks 3 (4:2:0, MCU 16x16) or 1
   (4:2:2, MCU 16x8), COMP3; DATA_SIZE and MCU from the MCU-rounded size.
3. Line offsets - 1.
4. Huffman tables: LUT select 8, auto-increment; luma AC (162 entries),
   luma DC (12 + 2 padding), chroma AC (162), chroma DC (12); two 16-bit
   entries a word, each "code length << 8 | low 8 bits of the code", in
   HUFFVAL order of the Annex K tables (175 words).
5. BS: output enable, burst 64; CROP_ST bit 31 cleared; CFG uv swap (bit
   19, and 25) from `jpeg_enc_uv_swap` (default 1); SDE off.
6. Y / UV addresses (high words 0); for rotation 2 (90 clockwise) and 3
   (180) both start addresses move up by `y_lofs * pad` (UV: half of
   that), `pad` being the bottom padding to 16 lines: the engine reads
   bottom-up.
7. Format transform (CFG 24), restart (RSTR = n - 1, CFG 1).
8. BS_BUFLEN = buffer size - header, BS_STADR = buffer + header,
   BS_ADDR_H = 0x100. The header length is chosen so this is word aligned.
9. CFG rotation 27:26 (1: 90 counter-clockwise, 2: 90 clockwise, 3: 180, as
   `rotation_type`; the stream's SOF swaps width and height for 1 and 2).
10. 4:2:0 only: PAD right/bottom (swapped for rotation 1 and 2), NEW_DMA.
11. INT_EN |= frame end | buffer end | decompression error (0x19).
12. CFG FLUSH_EOF; BS burst.
13. Start: CFG bit 0 cleared (encode); CTRL = SRST, poll CTRL bit 3 clear
    (<= 1000 reads); clean the bitstream buffer's cache; CTRL = ACT.

Interrupt: read INT_STA & INT_EN, write INT_EN = 0, INT_STA = status. Frame
end: BS_CODECLEN is the scan length including EOI; the JPEG is
header + BS_CODECLEN bytes. Buffer end: the vendor continues into a second
("next") buffer when one was given (`bs_addr_pa2`), else fails the job.
Timeout (`gSWTimeoutPeriod`, 2000 ms): with `timeout_check_framend`
(default 1) a frame end found in INT_STA without its interrupt completes
the job normally (`timeout_check_framend_ok` counts those), otherwise the
engine is reset and the job fails.

## The header (written by software)

The engine writes only the entropy-coded data and EOI; software writes
everything before it into the bitstream buffer. The vendor copies a
589-byte template (SOI, DQT with both tables, SOF0, DHT with the four
Annex K tables, SOS; 595 with DRI), patches the size, sampling (0x22 4:2:0,
0x21 4:2:2) and Q tables, and if `bs_addr_pa + header` is not word aligned
moves the whole JPEG 1..3 bytes into the buffer (`bs_offset`, reported in
the result). The open driver writes SOI, APP0 JFIF, DQT, SOF0, DHT, DRI (if
a restart interval is set), and pads with a COM segment of 5..7 bytes so
the scan starts word aligned; the JPEG always starts at the buffer
(`bs_offset` 0). The buffer must be larger than 849 bytes (vendor check).

## Quantisation and bit-rate control

Quality q (1..100) scales the Annex K tables the IJG way: factor 5000 / q
below 50, 200 - 2q from 50, entry = (std * factor + 50) / 100 clamped to
1..255; q >= 100 gives all ones.

Rate control (per channel, `VDOJPGE_SET_JPEG_RC`): frame target =
bitrate / 8 * incr / base bytes, bounds +-5 %. CBR: after each frame,
outside the bounds the quality steps by 2 (limits 5..99 and min/max
quality). VBR: fixed quality (`base_qp`) until the bytes of the last
second exceed bitrate / 8, then CBR from that quality, back to VBR when CBR
climbs above it. The vendor also runs the rho prediction
(`jpgbrc_predict_quality`, from RHO_*) but in this ("BRC2") mode the
predicted QF does not set the tables; the open driver keeps it for
`/proc/kdrv_jpeg/rc` only.

## Decode (vendor `jpeg_dec_trigger`; not driven by the open driver)

Header parsed in software (`jpg_parse_header`); hardware decode only for
baseline 3-component 4:2:0 (the vendor sends everything else, and parse
errors 0xC005, to the software decoder). Decode Huffman tables go through
LUT selects 2 (mincode) and 4 (base index) plus a symbol table, Q tables
as for encode; the output is NV12 with line offset ALIGN64(width), CbCr at
Y + ALIGN64(w) * ALIGN16(h); BS_STADR = bitstream + header (word aligned:
`kdrv_videodec_jpeg_get(1)` returns the shift that makes it so), burst
off, INT_EN 0x19, CFG bit 0 set, software reset, ACT.

## Software decoder interface

`kdrv_jpgdec.ko` (libjpeg port) calls `jpeg_register_func(&func)` with
`func.jpg_sw_dec(JpgSWDec *)`; `JpgSWDec` is `{img_width, img_height,
bg_width, bg_height (out), uv_swap, jpeg_hdr_addr (JPEG, kernel virtual),
bs_size, yuv_addr_va (out buffer), raw_size, error_type (out)}`;
`jpeg_deregister_func()` on unload. The layout matches NS02501's GPL
`jpeg_api.h` and the vendor's use of it.

## kdrv API (vendor layouts, see the headers)

Encode channel ids are `chip << 24 | 0x4200 << 8 | chn`, decode `... |
0x3300 << 8 | chn`. `kdrv_videoenc_jpeg_set` ids: 2 rate control
(`KDRV_VDOJPGE_RC`, 8 words: enable, base_qp, vbr_mode, min, max, bitrate,
frame_rate_base, frame_rate_incr; the vendor kflow sends enable 0 when
vbr_mode is 2 = fixed quality), 3 callback (`KDRV_CALLBACK_FUNC *`, one
for all channels), 4 frame parameters (`KDRV_VDOJPGE_PARAM`, 108 bytes),
5..7 OSG. `get`: 0 rc, 1..3 OSG, 5 chip info `{chip, engine, chan}`, 6
counters. Vendor `kdrv_videoenc_jpeg_trigger(id, param, user_data)` takes
the parameters again; the callback gets `(KDRV_VDOJPGE_RESULT *,
user_data)` = `{status 0 / 0xFFFF, job_id, bs_len (header included), 0,
bs_offset}` from a tasklet. Without a callback the trigger waits.

Decode: `set` 4 callback; `get` 1 shift offset, 3 chip info;
`kdrv_videodec_jpeg_trigger(id, KDRV_VDOJPGD_PARAM * (76 bytes), user)`,
result `{status, job_id, width, height, ALIGN64 width, ALIGN16 height, 4}`.

`jpeg_open/close(chip, engine, io_addr)`, `jpeg_get_bssize(io_addr)`,
`jpeg_get_brcinfo(rho[7], io_addr)`, `jpeg_set_config(id, v)` / 
`jpeg_get_config(id)` (0: check DMA idle, 1: frequency) are the engine
level exports.
