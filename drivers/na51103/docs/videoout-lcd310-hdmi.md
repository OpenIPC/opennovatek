# LCD310 and the HDMI transmitter (NA51103)

The local monitor path of the AHB80N04R-MH-V3 DVR and the NBD80N32RA-KL-V3
NVR: LCD310 (the SDK's "LCD300") composes up to three planes onto a
desktop, scales it to the screen and drives the HDMI transmitter and the
VGA DAC with the same picture. Modules: `open_lcd_codec`,
`open_nvt_hdmi20`, `open_flcd300-common`, `open_flcd300-drv`,
`open_flcd300-pip` (the TV encoder / VGA DAC and LCD210 are in
[videoout-lcd210-tve.md](videoout-lcd210-tve.md)).

Sources, in order of weight:

- the vendor's NA51103 modules (`flcd300-*.ko`, `nvt_hdmi20.ko`,
  4.19.148, not stripped): which registers they write, with what, in which
  order; the ioctl numbers and sizes of their handlers;
- the NT9832x (NA51068) SDK's headers for the same blocks (`lcd300_fb.h`,
  `lcd300_api.h`, `codec.h`, `hdmitx_reg.h`): the user-space structures;
- OpenIPC U-Boot's `drivers/video/novatek/nvt_disp.c` / `nvt_hdmi.c`
  (GPL-2.0+, NA51068: the same LCD310, an HDMI 1.4 transmitter with the
  same controller registers);
- qemu-bench's `nvt-lcd300` and `nvt-hdmi` models, which the modules were
  tested against.

What was not verified on hardware is marked as such below.

## Device tree nodes

| Node | Compatible | Base | IRQ | Clock (`clk_get(NULL, name)`) |
|---|---|---|---|---|
| `lcd3@f0800000` | `nvt,lcd300` | 0xF0800000 | SPI 18 | `f0800000.lcd3` |
| `lcd3@f0810000` | `nvt,lcd300_1` | 0xF0810000 | SPI 19 | `f0810000.lcd3` (absent in the 5.10 tree) |
| `hdmi@0` | `nvt,hdmi_top` | 0xF0880000 | SPI 52 | `f0880000.hdmi` |

The clock driver releases the blocks' resets and gates when the clocks are
prepared and enabled; the pixel clock is `clk_set_rate()` on the LCD's clock
(the vendor sets the parent PLL first, then the divider; so does
`platform_chg_clk()`).

## LCD310 registers

All 32 bits. "pair(hi, lo)" is `hi << 16 | lo`.

| Offset | Name | |
|---|---|---|
| 0x000 | CTRL | bit 31: take the shadow registers at the next frame (cleared by the controller) |
| 0x004 | BG_SIZE | desktop size, pair(h, w) |
| 0x008 / 0x00C | BG colour | Y; pair(Cr, Cb) (2048: no colour) |
| 0x010 + 0x28·n | channel n | n = 0..2, see below |
| 0x0B0 + 0x28·n | CSC n | RGB-to-YUV for channel n: nine words of coefficients pair(c[2k+1], c[2k]), clip at +0x24 [2:0] |
| 0x150 + 8·n | colour key n | two words (field layout unverified) |
| 0x170 + 8·n | preload | plane n's window in the 1536-entry line FIFO, pair(start, end) twice (luma, chroma); the enabled planes share it by bits per pixel (vendor `dev_set_preload_fifo`, `l3_preload_split`). With all of it on plane 0 the planes still show, but at 1920x1080 the write-back writes nothing |
| 0x190 | MIXER | plane of layer 0/1/2 in [1:0] [3:2] [5:4] |
| 0x194 + 4·n | blend n | layer n's blending (0..255 in [7:0]) |
| 0x1A4 / 0x1A8 / 0x1AC | interrupt status / enable / clear | bit 5: frame end |
| 0x1D0 | colour bar generator | 0 off |
| 0x1E0 | frame reset | |
| 0x1E4 + 4·n | channel n position | pair(y, x) on the desktop |
| 0x400 | SDI bypass | bit n: channel n's input scaler off |
| 0x404 / 0x408 | SDI algorithm | 0 |
| 0x40C + 0x14·n | SDI n | +0 source pair(h, w), +4 destination, +8 step pair(h·4096/dh, w·4096/dw), +0xC divisor pair(v, h), +0x10 averaging (0x300 << 16 \| vmask << 8 \| hmask) |
| 0x45C + 8·n | SDI crop | pair(w, 0), pair(h, 0) |
| 0x500..0x518 | SDO | output scaler, desktop to screen: bypass (bit 8 on, [1:0] = 3 for 1:1), algorithm, source, destination, step, divisor, averaging as SDI |
| 0x51C..0x528 | SDO1 | the second output scaler (the write-back's): destination, step, divisor, averaging as SDO; `0x500` bit 1 bypass, bit 5 its crop, bit 9 on |
| 0x52C + 8·n | SDO n crop | x \| w << 16, then y \| h << 16 (0: off) |
| 0x53C | WB_CTRL | write-back: bit 0 on, bit 2 the CbCr DMA (4:2:0, NA51103), bit 4 the source (0 SDO1, 1 the screen as the timing generator sends it), [12:8] FIFO threshold (the vendors' 16; 8 on NA51068, where 16 makes about one frame in 250 underrun from its fifth line on); NA51068 writes its DMA channel in bit 3 |
| 0x540 | WB_XY | pair(y, x): the picture in the buffer (x even) |
| 0x544 | WB_SIZE | pair(h, w): the buffer (at most 1920x1080) |
| 0x548 / 0x550 | WB_ADDR / WB_CADDR | the buffer; the CbCr plane (4:2:0: + w·h) |
| 0x558 | WB_FMT | 0 YUV 4:2:2 (U Y0 V Y1), 1 4:2:0, 2 SCE (NA51103; NA51068 has no format: 4:2:2) |
| 0x564 / 0x568 | WB_LOFS / WB_CLOFS | line offsets in 32-bit words (NA51103) |
| 0x744 | DDR_REQ | bit 31: the planes ask the DDR arbiter at high priority when their line buffer runs low; bit 0 written as 1 with it (both vendors) |
| 0x748 + 8·n | DDR_REQ_TH | plane n: luma pair(high, low), +4 chroma, in line-buffer entries (0..1023): below low the requests go at high priority until high. The vendor's (NA51068 `dev_construct`, NA51103 stock firmware): on, 128 / 32 everywhere |
| 0x760 / 0x764 | DDR_REQ_CNT / MAX | high-priority requests (read), and the largest count |
| 0x800 | VTC_CTRL | bit 0 timing generator on; bits 19, 16, 7, 1: the mode the vendor runs (RGB out, HDTV) |
| 0x804 / 0x808 | H timing | pair(back porch, front porch); pair(sync, active) |
| 0x80C / 0x810 | V timing | the same, lines |
| 0x814..0x834 | VTC CSC | YUV-to-RGB for the output, nine words; 0x838 = 1 enables it |
| 0x840..0x84C | BT.1120 timing | total pair(vtotal, htotal), active, V blanking, H blanking − 8 |
| 0x854 | frame reset | |

Channel registers (base 0x010 + 0x28·n):

| +Offset | | |
|---|---|---|
| 0x00 | ADDR0 | buffer (luma) |
| 0x04 | ADDR1 | chroma (4:2:0: ADDR0 + stride·height) |
| 0x08 | SIZE | the part shown, pair(h, w) |
| 0x0C | Y_XY | byte offset of that part: 4:2:0 `y·stride + x`, RGB `bpp·(y·stride + x)/8` |
| 0x10 | CBR_XY | 4:2:0: `y/2·stride + x` |
| 0x14 / 0x18 | Y_OFS / CBR_OFS | bytes skipped at each line end |
| 0x1C | SC_SIZE | after the input scaler, pair(h, w) |
| 0x20 | ALPHA | [31:24] alpha for ARGB1555 A=1, [23:16] for A=0, [15:8] global |
| 0x24 | CTRL | bit 31 on, bit 30 byte order (`fmt_swap`), [3:0] format; the driver always sets `4 << 20 \| 1 << 18 \| 0xC000 \| 32 << 4` (reload, burst) |

Formats (CTRL [3:0], `lcd310_logic.h`): 0 RGB565, 1 ARGB1555, 2 RGB888 in
32 bits, 3 ARGB8888, 4..7 1/2/4/8 bits a pixel through the palette, 8 YUV
4:2:2 packed, 9 YUV 4:2:0 (luma plane, then CbCr interleaved). CTRL bit 30
is the SDK's `channel_t.fmt_swap` ("0: ARGB/CbYCrY format, 1: RGBA/YCbrYCr
format"; the vendor's `dev_channel_cfg()` writes it there): both vendors
and this driver leave it clear, so 4:2:2 is Cb Y0 Cr Y1 (the HDAL's
`YUV422_ONE`, "UYVY"), the order the write-back writes and LCD210 reads. The controller fetches 128 bits at a time: buffer and crop
offsets must be 16-byte aligned.

Input scaler coefficients (from the vendor driver's tables): divisor
`4096 / ceil(src/dst)` rounded (1:1 and up-scaling 0x1000, at most 8:1
down); horizontal averaging mask 0x18, 0x38/0x1C (exactly 3:1), 0x3C,
0x7C/0x3E, 0x7E, 0xFE/0x7F, 0xFF by ratio; vertical: divisor 0x800, 0x555
(exactly 3:1) or 0x400, mask 6, 7/0xF. Up-scaling to 4×.

Mode sequence (`l3_write_mode()`): interrupts off, timing generator off,
background, preload (NA51068: all to plane 0; NA51103: the split for the
planes already shown, on the new desktop), YUV-to-RGB CSC on, output scaler, H/V timing,
BT.1120 timing, VTC_CTRL mode, CTRL bit 31, frame-end interrupt on, timing
generator on. The planes are written separately (`l3_write_plane()`),
followed by CTRL bit 31. `tests/flcd300_test.c` checks both against a fake
register file; qemu-bench shows the planes.

Timings: CEA-861 for 480p, 576p, 720p50/60, 1080p24/25/30/50/60, 2160p25/30;
VESA DMT for 800x600, 1024x768, 1280x1024, 1600x1200, 1440x900, 1680x1050;
CVT reduced blanking for 1920x1200 and 2560x1440 (30 Hz at half the clock).
The vendor's own timing tables were not compared value by value.

## HDMI transmitter registers

| Offset | | |
|---|---|---|
| 0x000 | SYS | bits 0, 2 reset (pulsed at start), 4 enable, 12 pixel clock stable (read), 13 hotplug (read), 14 receiver sense (read), 16 audio mute (samples sent as zero), [29:24] input component order (`0 \| 1 << 26 \| 2 << 28` for LCD310's RGB) |
| 0x020 / 0x024 | interrupt status (write 1 to clear) / enable | bit 1 receiver sense, 2 hotplug, 3 vsync, 4 pixel clock stable, 5 audio clock regeneration overrun, 6 CTS changed |
| 0x028 | acknowledged by writing back its value before the InfoFrame |
| 0x070 | audio: bit 0 CTS from 0x074 (0: measured), 1 N/CTS packets (set at reset), 4 audio sample packets on, [27:8] N |
| 0x074 / 0x078 | [19:0] CTS: the software value / the one the transmitter measures (read) |
| 0x080 | IEC 60958 channel status for the sample packets: [27:24] sample rate (0 44.1, 2 48, 3 32 kHz; 0xF at reset) |
| 0x084 | channel status: [3:0] word length (2: 16 bits) |
| 0x088 | bit 0 HDMI (1) / DVI (0); bit 10 mute state (read, 1 muted); [20:16] samples in the audio FIFO (read) |
| 0x090 | packet enables: [1:0] AVI, [5:4] audio InfoFrame, [9:8] vendor InfoFrame, [11:10] GCP; the vendor turns on 0x1511 at open and 0xC33 for HDMI |
| 0x100..0x110 | AVI InfoFrame: header 0x82 0x02 0x0D and checksum, then the data bytes |
| 0x140..0x14C | audio InfoFrame: header 0x84 0x01 0x0A and checksum, then the data bytes |
| 0x170..0x178 | vendor InfoFrame (HDMI_VIC for VICs 93..95, 98) |
| 0x1B0 | 0x10 sound and picture, 0x01 muted |
| 0x2C0..0x2D4 | SCDC / scrambling (unused below 340 MHz) |
| 0x500 | [1:0] video source: 1 LCD310 #0, 2 LCD310 #1 |
| 0x200 + 4·n, 0x600 + 4·(n − 0x80) | PHY register n (one byte a word) |

PHY start (`ht_phy_on()`; *t* the TMDS clock = pixel clock at 8 bits):
PHY 9 = 0x43, 5 = 5, 1 = 1, 7 = 0x3C, 8 = 0, 1 ms, 7 = 0x34; then by *t*:
≤ 27 MHz PHY 0 bit 4 set, PHY 5 = (PHY 5 & 0x33) | 0xC8; ≤ 80 MHz bit 4
clear, | 0xC4; above, | 0x04. PHY 8 = 8, 10 ms, PHY 1 = 0. Trims: from the
eFuse (`EFUSE_HDMI_TRIM_DATA`, 0x109): resistor [4:0] → PHY 0xC; lane
swing VL (data[0] >> 5 | data[1] << 11, used when < 0x1000) → PHY 0x9D,
0x9E, 0x9F, 0x7B [7:5] = VL [2:0], [5:3], [8:6], [11:9]; without it PHY 0xC
= 0xD and those [7:5] = 4. Then by band:

| *t* | 0x7B/0x9D/0x9E/0x9F [4:0] | PHY 8 | 0x98 | 0x99 | 0x0E | 0x9B | other |
|---|---|---|---|---|---|---|---|
| ≤ 110 MHz | 0 0 0 0 | 0x08 | 0x00 | 0x00 | 0x00 | 0x00 | |
| ≤ 220 MHz | 0 0 0 0 | 0x18 | 0x11 | 0x00 | 0x01 | 0x11 | |
| ≤ 330 MHz | 4 4 4 0 | 0x48 | 0x44 | 0x01 | 0x12 (0x14) | 0x22 (0x44) | (PHY 0xB = 0xD): `Termination_enhance` |
| above | 0x1B ×4 | 0xF8 | 0xFF | 0x0F | 0x33 | | PHY 0xB = 5 |

then PHY 0x7C = 0xF, 0x9A = 0, 10 ms, 0x7C = 0xF, 0xD = 0xF8, 9 = 0x43.
Stopping: PHY 9 = 0x42. The ≤ 220 MHz values match what the NT9832x U-Boot
writes for 1080p on NA51068 (recorded in qemu-bench); the others are only
from the NA51103 module.

Audio (`ht_audio_setup()`, `ht_audio_on()`; the vendor's
`hdmitx_set_config(HDMI_CONFIG_ID_AUDIO / _AUDIO_STREAM_EN)`, the same in
the NA51068 and NA51103 modules): the transmitter takes I2S from the SoC's
HDMI audio port (NA51068 SSP 6, NA51103 DAI 5) with no input select of
its own. 0x070 keeps bits 1..7, clears bit 0 (CTS measured) and gets
N << 8 (6144 for 48 kHz, 6272 for 44.1, 4096 for 32, at every TMDS
clock); 0x080 [27:24] the channel status rate; 0x084 [3:0] = 2 (16
bits); the audio InfoFrame 0x700A0184, 0x00000001 (two channels), 0, 0.
The vendor does this before the HDMI / DVI choice and sets 0x070 bit 4
after it, for any HDMI sink, at 48 kHz (its default). The open driver
does the same for a sink whose EDID has basic audio or an LPCM 48 kHz
audio descriptor (or no EDID), and leaves 0x070 bit 4 and 0x090 [5:4]
off for a DVI one or an HDMI one without sound.

Transmitter start (`ht_start()`): reset pulse, scrambling off, PHY,
interrupts, packets 0x1511, enable, mute; AVI InfoFrame (RGB, BT.709, the
picture aspect, VIC, or VIC 0 for VESA timings — the vendor put its own
ids 163.. in the VIC field), HDMI_VIC InfoFrame, source, component order;
wait (≤ 100 ms) for the pixel clock; HDMI or DVI mode (DVI when the EDID
has no HDMI block); packets 0xC33; unmute and wait (≤ 100 ms) for bit 10.

EDID: over an ordinary I2C adapter (bus 3 on these boards, as the vendor's
`i2c_get_adapter(3)`), E-DDC segment pointer 0x30 for blocks past the
second.

Hotplug, as the vendor's `hdmi_isr()` and polling thread use it: interrupt
`0x020` bit 2 (a hotplug change; bit 1 receiver sense) with `0x000` bit 13
low is an unplug; a plug-in is found by looking at bit 13 (the vendor every
50 ms, the open driver every 100 ms and on the interrupt). The open driver
also takes an interrupt with the monitor in before and after as a possible
monitor swap: it reads the EDID again and restarts if it changed. The parser fills the vendor's `struct edid_info` list from the
standard, established and detailed timings and the CEA video data block.

## lcd_codec

Codec ids are the vendor's `output_type_t` numbers. HDMI (open_nvt_hdmi20):
40 1440x900, 41 1920x1200, 42 480p, 43 576p, 46 1024x768, 49 1680x1050,
50 1280x1024, 51 1080p60, 52 2560x1440@60, 53 720p60, 54 2160p30,
56 2560x1440@30, 57 1600x1200, 81 720p50, 82 1080p30, 83 1080p25,
92 1080p50, 93 2160p25, 94 1080p24, 97 800x600, 98 2160p60, 99 2160p50.
VGA (open_nvt_tve100): 7 800x600, 8 1024x768, 11 1080p, 13 1280x1024,
16 1600x1200, 18 720p, 19 2560x1440. CVBS: 0 NTSC, 1 PAL.

## Write-back

The vendor's `flcd300-drv` (`dev_output_scaler1()`,
`dev_setting_write_back()`, the register writes of its tasklet; NA51068's
`flcd300-pip` writes the same registers without the format, CbCr and
line-offset ones) and `flcd300-pip` (the ioctls, `lcd_vg_push_new_wbidx()`),
reversed from the AHB80N04R-MH-V3 and AHB80N16T-LM-V2 builds:

- The picture is the desktop scaled by SDO1 to the buffer's size less the
  margins (`wb_lx`, `wb_ty`, `wb_rx`, `wb_by`; `wb_lx`/`wb_rx` made even),
  placed at (`wb_lx`, `wb_ty`) of a `wb_width` x `wb_height` buffer. The
  vendor limits this "FHD path" to 1920x1080.
- `LCD300_IOC_SET_FHD_WB` (32 bytes; the AHB80N04R-MH-V3 App sets it at
  start, from `XmCap_Comm_changeVoWbcStatus`, with its SD output's size):
  one buffer, the format as it was (4:2:2); enabled without memory it
  fails (`-EFAULT`, the vendor's "no writeback memory").
- `LCD300_IOC_SET_WRITEBACK`: XM's 52-byte `struct lcd300_write_back_xm`
  (format 0 / 1 / 2) on NA51103; the SDK's 16-byte `struct
  lcd300_write_back` (whole desktop, 4:2:2) on NA51068.
- `LCD300_IOC_SET_WBADDR_EX`: a ring of 3..5 buffers and a shared memory
  (64-byte aligned, a multiple of 128 bytes). Its first half is LCD310's,
  `{ 0x35738968, write index }`, its second LCD210's, `{ 0x35738968, read
  index }` (`LCD200_IOC_SET_WBADDR_EX` on LCD210's framebuffer, the
  vendor's `dev_set_write_back()`, writes it with index -1). At each
  LCD310 frame end, once both halves carry the magic, `0x548` takes
  `wb_ba[write % n]` and the write index moves on; at each LCD210 frame,
  read = write - `wb_guard_buf`, plane 0 shows `wb_ba[read % n]` (4:2:2):
  the HD picture on the CVBS output.
- The vendor's IRQ handler counts `0x1A4` bit 4 (underrun) and bit 6
  (write-back FIFO over-run); a written frame has no status bit of its
  own, it is in memory at the next frame end.
- XM's write-back jobs (the vendor's `wb_add_one()`, `set_wb_action()`,
  `lcdvg_get_wb_doqueue_addr()`): `LCD300_IOC_WB_52` queues a 44-byte
  `struct lcd300_wb_job` (width, height, a control bit, format, valid,
  paddr, margins; valid 0: not queued); at the next frame end the
  write-back goes to its buffer, at the one after it is finished;
  `LCD300_IOC_WB_53` (an `_IOW` number that copies out) takes the oldest
  finished one, `{ width, height, 0.., paddr, 0.. }`, waiting up to 100
  jiffies (-2, `-ENOENT`, then: "timeout!!!"); `LCD300_IOC_WB_56` copies
  out a constant `{ 80, 80, 80, 0 }` from the vendor's rodata. The vendor
  leaves the write-back on the last job's buffer (still writing it while
  the caller reads it); the open driver goes back to the setting from
  before the jobs. The stock Apps send none of the three.

The open modules: `l3_wb_regs()` / `l3_write_wb()` (`lcd310_logic.h`),
`lcd310_set_writeback()` / `lcd310_writeback_addr()` (open_flcd300-drv),
the ioctls and the ring in `flcd300-pip/flcd300_wb.c`, the LCD210 side in
open_flcd200-pip.

## Colour blocks and the hardware cursor

From the vendor's NA51103 `flcd300-drv` (`dev_construct()`, its tasklet,
`dev_setting_contrast_enhance()`, `lcd310_dev_set_sharpness()`, the IQ
proc files, `dev_ioctl()`'s cursor case) and NA51068's `flcd300-pip`
(the same blocks, channel 0 only), with the SDK's `dev.h` names. "Plane"
is the input channel: 0 the video (fb0), 1 the GUI (fb1); channel 2 has
none of these.

| Offset | | |
|---|---|---|
| 0x0B0 + 0x28·n | CSC n, RGB to YUV | +0 in_off0 \| in_off1 << 16, +4 in_off2, +8 out_off0 \| out_off1 << 16, +0xC out_off2, +0x10..+0x20 c0..c8 two a word; rows Y, Cb, Cr, columns G, B, R, in 2048ths on 12-bit samples; +0x24 clips. The vendor loads BT.601 limited ([1032, 201, 526], [−596, 899, −303], [−754, −145, 899], out offsets 256, 2048, 2048) on every channel (a YUV format bypasses it); plane 1's Y offset is 0x100 − `dark_level` (64) |
| 0x204 + 0x18·n | contrast enhancement | +0 / +4 two block sizes pair(h − 1, w − 1), +8 / +0xC 2^27 / (w·h), +0x10 blend [7:0] (128), threshold [15:8] (3), strength [25:16], bit 31 on. The blocks: the smallest s with W / (16 << s) and H / (9 << s) at most 256 (then 5 and 3), w rounded down to 4, h to 2 |
| 0x300 + 0x14·n | YUV adjust | bit 0 brightness on, 1 contrast on, 2 hue / saturation on, [5:4] contrast mode (0 standard, 1 shadow, 2 highlight), [15:8] brightness (signed), [23:16] contrast (128 unchanged); +4 / +8 the six sectors' hue (signed degrees, −45..45), +0xC / +0x10 their saturation (128 unchanged) |
| 0x340 + 0x14·n | Y gamma | four words of segment start indexes (a byte each), +0x10 sixteen 2-bit splits (1 << split points a segment); 0x380 + 0x40·n the 32 12-bit points two a word; 0x368 bit n on |
| 0x600..0x6C0 | sharpness filters | shared: two 5x5 high-pass filters, edge weights, a Gaussian, non-linear gains (the vendor's table) |
| 0x6C4 / 0x6C8 + 0x18·n | sharpness | bit n on / six words: filter enables, gains [9:0], clips, coring, peak gains |
| 0x700 | cursor | [11:0] x, [27:16] y of the image's top left (no hot spot), bit 30 the twin display's side, bit 31 on |
| 0x704 + 4·k | cursor colours | pixel value k + 1: Y << 16 \| Cb << 8 \| Cr (from RGB: Y = (257R + 504G + 98B)/1000 + 16 ..., the low byte of each component) |
| 0xE000..0xE7FC | cursor image | 64x64 at 4 bits a pixel, 32 bytes a line: fb_cursor's image (first pixel in the high nibble) and its mask anded, the nibbles swapped |
| 0x814..0x838 | the screen's CSC | YUV to RGB, the channels' layout, rows G, B, R (BT.601 limited: in offsets −256, −2048, −2048; [2384, −803, −1665], [2384, 4131, 0], [2384, 0, 3269]); 0x838 = 3 |

The vendor's defaults, written at the first update and by the open driver
at each mode: YUV adjust off (contrast 128, saturations 128), the Y
gamma on with its curve (indexes `0x0c0a0800 0x100f0e0d 0x14131211
0x1c181615`, splits `0xa4000017`, 32 points from 0x1f to 0xfff: identity
on 8-bit samples), contrast enhancement on at strength 20, sharpness off
(gains 8 and 16), the cursor's 15 colours, the cursor off. The
arithmetic of the blocks is not in the vendor's code; qemu-bench applies
an approximation (its docs).

## Not implemented / not verified

- The colour blocks' arithmetic on silicon (qemu-bench approximates it);
  NA51068's vendor programs channel 0 only, the open driver both on both
  chips.
- RLE GUI compression, palette formats,
  BT.1120 / external RGB pin output, twin monitor, LCD310 #1.
- CEC, HDCP, SCDC/scrambling, the vendor's per-monitor PHY "hotfix"
  table; HDMI audio at other rates than 48 kHz (both SoCs' HDMI audio
  ports play 48 kHz only).
- On hardware: nothing of this has run on a board yet. The colour-key
  field layout and the meaning of CTRL bits 14/15 and 18..23 are taken
  from what the vendor writes, not understood.
