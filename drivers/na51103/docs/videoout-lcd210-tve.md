# LCD210 and TVE100 (the second display path)

NA51103 has two display controllers: the LCD310 (`lcd3@f0800000`, HDMI and
VGA) and the LCD210 (`lcd2@f0820000`, `"nvt,lcd200"`, SPI 20), a Faraday
FTLCDC210 derivative that the SDK calls "lcd200". The LCD210 feeds the TV
encoder (BT.656, CVBS out) or, through the VGA DAC, a VGA monitor. The TV
encoder and both video DACs are the TVE100 block (`tve@f0840000`,
`"nvt,tve100"`, SPI 51, clock `f0840000.tve`).

Worked out from the vendor's `nvt_tve100.ko`, `flcd200-drv.ko`,
`flcd200-pip.ko` (not stripped), the register names of the NA51068 SDK's
`tve100_reg.h` and `lcd210/dev.h` (same blocks), and the timing tables in
`flcd200-common.ko`'s data, which are the standard CEA / VESA / BT.656
timings. Nothing here was checked on hardware. qemu-bench models both
(`nvt-lcd210` / `nvt-tve100`, LCD210's picture on its own console,
`screendump f.ppm lcd210`); the smoke tests check that picture
(`tests/qemu-shots.py`).

## TVE100 (0xF0840000)

| Offset | Name | Fields |
|---|---|---|
| 0x00 | FORMAT_CTRL | [1:0] TV format: 0 NTSC, 2 PAL |
| 0x04 | INPUT_CTRL | input control word: 2 or 6 (from the LCD210) |
| 0x08 | OUTPUT_CTRL | 0 |
| 0x0c | PD_CTRL | 0 (encoder DACs powered) |
| 0x40 | AUTO_DET_EN | bit 0 op_en_sel, 1 fw_op_en, 2 hw_op_en (CVBS plug detection); bit 4/5 clear plug-in/out status |
| 0x44 | DAC_PD_CTRL (CVBS DAC) | bit 0 analog power down, bit 1 digital power down, [11:4] full-scale trim, [13:12] comparator reference, bit 14 cleared when the package has CVBS |
| 0x48 | DAC_VAL | [9:0] fixed DAC value while detecting (`cvbs_comp_in_fixdc`, 0x200) |
| 0x4c / 0x50 | DET_INTEN / DET_INTSTS | bit 0 plug in, bit 1 plug out |
| 0x54 | DAC_COMP_INV | bit 0 set for plug-in detection |
| 0x58 | VGA_DAC_PD | bit 0 analog power down |
| 0x5c / 0x60 / 0x64 | VGA R / G / B DAC | bit 0 power down, [11:4] trim |
| 0x68 | DAC_TOP_CTRL | [1:0] VGA DAC source: 0 LCD210, 1 LCD310 output 0, 2 LCD310 output 1 |
| 0x6c | TEST_CTRL | [1:0] test mode: 2 while detecting, 0 otherwise |

`platform_video_dac_config(item, value)` (exported, used by the LCD
drivers and `/dev/tve100`) numbers the fields as the NA51103 build does,
one more than the NA51068 SDK's list: 0 CVBS analog pd, 1 CVBS digital pd,
2 0x44 bit 14, 3 VGA analog pd, 4-6 VGA R/G/B pd, 7 CVBS trim, 8-10 VGA
R/G/B trim, 11 VGA source, 12 detection enables.

E-fuse `EFUSE_CVBS_VGA_TRIM_DATA` (0x10a): [6:0] CVBS trim (valid 26..59,
else 0x20; NA51068's build 0xf0, the reset value: 0x20 gave an NT98321's
composite out no picture); [13:7] the VGA trim's low bits, the field being `0x80 | them`
(valid 0xa8..0xe3, else 0xb4, for all three). `EFUSE_ABILITY_CVBS_AVL`
(0x1006) says whether the package has CVBS; without it only the VGA codecs
register.

`/dev/tve100` (magic `'t'`, a 4-byte `{ int data; }`):

| Command | |
|---|---|
| `0xc0047401` TV_DEV_SET_EN | 1: CVBS DAC on (items 0, 1 = 0), 0: off |
| `0xc0047402` VGA_DEV_SET_EN | 1: VGA DACs on and `PIN_FUNC_MISC` / `PIN_MISC_CFG_VGA_HS` muxed; 0: HS unmuxed, 16 ms, DACs off |
| `0xc0047403` | the VGA source (item 11) |

Other `'t'` commands return 0, other magics `-ENOIOCTLCMD`, as the vendor's.

lcd_codec ids (the SDK's `output_type_t`, not `video_out_type_t`): 0
TV_NTSC, 1 TV_PAL, 8 VGA 1024x768, 11 VGA 1920x1080, 13 VGA 1280x1024, 16
VGA 1600x1200, 18 VGA 1280x720, 19 VGA 2560x1440, 7 VGA 800x600. On
`setting()`: TV picks the format (`platform_tve100_config`); VGA points
0x68 at the source in the tunnel data and powers the four VGA DAC parts,
except the first time when `vga_dac_skip_ctrl` is set (the boot logo's
DAC stays as it is; the parameter then clears itself).

CVBS plug detection runs only with `hotplug_enable=1` (the boards load
with 0) and a CVBS package, as the vendor's: `plug_in_init()` (detection
off, 0x54 bit 0, statuses cleared, test mode 2, the fixed DC level, the
comparator reference); a tick every `cvbs_time_intvl` ms (500) while
unplugged: interrupts off, CVBS DAC on, 100 us, `fw_op_en` (0x40 bit 1),
statuses cleared, the plug-in interrupt on, 100 us, DAC off; the
interrupt (0x50 & 0x4c): plug-in -- its enable off, its status cleared,
and if the DAC was on, the DAC off and an event counted; plug-out -- its
enable off, the statuses cleared, an event counted. `plug_in_event_th`
(10) events: plugged (interrupts off, `op_en_sel` alone, test mode 0, the
plug-out reference, DAC on, statuses cleared, 0x4c = 2, `hw_op_en`);
plugged, each tick re-enables the plug-out interrupt and
`plug_out_event_th` (10) of its events go back to `plug_in_init()`. The
status register 0x50 is cleared only through 0x40 bits 4 / 5; the
comparator outputs (0x44 bits 30 / 31) are never read.

## LCD210 (0xF0820000)

| Offset | Name | |
|---|---|---|
| 0x000 | FEATURE | bit 0 enable, 1 panel on (RGB), 2 YUV420, 3 YUV, 5 scaler (no scaler on NA51103: kept 0), [9:8] blend, [11:10] PIP sub pictures, 12 cursor, 13 BT.656, 14 test pattern |
| 0x004 | PANEL_PARAM | [11] set for RGB output, [10:9] 3 RGB / 2 BT.656 |
| 0x008 / 0x00c / 0x010 | INT_MASK / CLEAR / STATUS | bit 2 frame done (the only one enabled) |
| 0x018 + 0x0c·p | plane p base address | |
| 0x100 | HTIMING | (hbp-1)<<24 \| (hfp-1)<<16 \| (hsync-1)<<8 \| (width/16-1) |
| 0x104 | VTIMING0 | vfp<<24 \| (vsync-1)<<16 \| (height-1) |
| 0x108 | VTIMING1 | vbp |
| 0x10c | POLARITY | bit 0 VS, bit 1 HS active low (3 for 1024x768) |
| 0x138 | HVTIMING_EX | high bits of the above (bits 8-9 of each) |
| 0x200 | SPANEL_PARAM | 0 |
| 0x204 | CCIR656 param | (bit 2 kept) \| 2: interlaced 8-bit |
| 0x208 | CCIR656 size | lines<<12 \| cycles a line ((hblank+width)·2+8) |
| 0x20c | field starts | field1<<12 \| field0 (NTSC 266/4, PAL 313/1) |
| 0x210 / 0x214 | v blanking | vb1<<12 \| vb0, vb2 |
| 0x218 | v active | (h/2)<<12 \| h/2 |
| 0x21c / 0x220 / 0x224 | h blank, -, h active | hblank·2, 0, width·2 |
| 0x300 | PIP blend | high<<8 \| low: the weights of sub pictures 2 and 1 while blending (255 opaque); the vendor writes 0x00ff at load, Sofia 0xffff |
| 0x304/0x308, 0x30c/0x310 | sub picture 1, 2 | x<<16 \| y, w<<16 \| h (11 bits each; the vendor sets 0x308 bit 27 after a window change) |
| 0x314 | layer priority | |
| 0x318 | image formats | plane p in [4p+3:4p]: 8 YUV422, 6 ARGB8888, 5 RGB888, 4 RGB565, 7 ARGB1555 (and 1 in [25+2p:24+2p]), 3 8bpp, 2/1/0 4/2/1bpp |
| 0x320 | colour key | |
| 0x400 | colour management 0 | [7:0] brightness, bit 7 the sign, -127..127; [13:8] saturation 0..63 (32 unchanged) |
| 0x404 | colour management 1 | hue: [13:8] \|cos\|, bit 14 its sign; [5:0] \|sin\|, bit 6 its sign; in 32nds (-32..32) |
| 0x408 | colour management 2 | sharpness: [19:16] K0, [23:20] K1 (0..15), [7:0] threshold 0, [15:8] threshold 1 |
| 0x40c | colour management 3 | contrast: [20:16] slope 1..31 in quarters (4 unchanged), [11:0] \|slope·128 − 512\|, bit 12 set when that is positive |
| 0x600 / 0x700 / 0x800 | gamma R / G / B | 256 entries four a word (entry 4k in [7:0]); the vendor loads its table (within 2 of identity) on RGB outputs only |
| 0x1200 | cursor place | [27:16] x, [11:0] y, bit 29 32x32, bit 28 (always set by the vendor) |
| 0x1204..0x120c | cursor colours 1..3 | Y << 16 \| Cb << 8 \| Cr |
| 0x1300..0x13fc | cursor image | 32x32 at 2 bits a pixel: lines 0..15 left / right 16 pixels at 0x1300 / 0x1340 + 4r, lines 16..31 at 0x1380 / 0x13c0; a line's bytes big-endian in the word |
| 0xa00 | palette RAM | two RGB565 entries a word |

Mode sequence (open_flcd200-drv `lcd200_hw_set_mode`): pixel clock
(`f0820000.lcd2`, 27 MHz for BT.656), FEATURE.enable off, BT.656 words
(TV only), colour management, PANEL_PARAM, 0x100-0x10c, 0x138, PANEL_PARAM
[10:9], 0x200 (RGB), formats, FEATURE (BT.656 or panel-on, enable),
clear and unmask the frame interrupt. The TV encoder is set up separately
by open_nvt_tve100 when the pip hands the mode to lcd_codec.

## What the traced vendor stack writes (ours now too)

Recorded in qemu-bench from NBD80N32RA-KL's flash (NA51068: the vendor
U-Boot, kernel, `flcd200-pip.ko`, `nvt_tve100.ko` and Sofia) with
`-global nvt-lcd210.trace=on -global nvt-tve100.trace=on`:

- U-Boot puts CVBS up with the pattern generator: the NTSC BT.656 words
  as ours, PANEL_PARAM 0x84, FB0 0x1e800000, no 0x318, FEATURE 0x26001
  (enable, BT.656, bit 14 colour bars, bit 17); TVE100 NTSC, CVBS DAC
  0x44 = 0xf0c (powered, trim 0xf0).
- FEATURE bit 17 (dev.h's `AXI_En`, "Double_En") is always set.
- PANEL_PARAM [2:0] = 4 (16 bits a pixel) besides 0x318's formats, bit 7
  clear, and bit 19 set and cleared again after a window or pip-mode
  change (an update strobe).
- 0x314 = 0xd8 (sub picture 1 over 2 over image 0) and 0x324 (the second
  colour key) = 0x01000000 at load; 0x300 = 0x00ff at load, 0xffff from
  Sofia.
- After a sub picture window change `pip_set_window()` writes 0x308 again:
  with bit 27 set, through a masked write that drops it -- the same value.
- `flcd200-common.ko`'s `platform_pmu_clock_gate()` (platform200_cb +
  48) switches the CVBS DAC (0x44 [1:0]; on only for 1). `flcd200-pip`
  calls it on `LCD200_IOC_SET_CHIPSTATE` (both chips), on NA51068 also
  in `pip_post_init()` (on) and `pip_post_cleanup()` (off); NA51103's
  `pip_post_init()` only on its error path (off). `dev_set_par()` calls
  +44, `platform_pmu_calculate_clk()` (pixel clock; VGA DACs), not this.
  Ours: `lcd200_hw_cvbs_dac()` at the same places (NA51068's build
  defines `LCD200_CVBS_DAC_AT_INIT`).
- Colour management after each mode (`dev_reset()`): 0x2000 (0x208d for
  PAL: brightness -13), 0x2000, 0x422008, 0x40000, masks 0x3fff, 0x7fff,
  0xffffff, 0x1f1fff. On top of them the IQ calls (`pip_set_iq()`:
  brightness through mask 0xff, sharpness 0xffffff, contrast 0x1fffff,
  hue 0x7fff, in that order) and the proc files (`brightness`,
  `saturation` 0x3f00, `hue`, `sharpness`, `contrast`): the field layouts
  in the table above, read from those functions and from the vendor's
  `brightness_show()` .. `contrast_show()`. (An earlier open driver
  packed them differently; it now writes the vendor's words.)
- The hardware cursor (`dev_cursor()`, `LCD200_IOC_SET_IOCURSOR`, a
  `struct fb_cursor`; its frame interrupt rewrites the place register
  while the cursor is on, followed in BT.656 by the PANEL_PARAM bit 19
  pulse); 32x32 at 2 bits a pixel only, colour map index i to `0x1200 +
  4i` (so index 0 lands on the place register: the SDK sample starts at
  1). No App on these boards uses it.
- Gamma: `lcd200_ctrl_enable()` writes `dev200_construct()`'s table on
  the RGB path only; no ioctl or proc changes it.
- Never used by either vendor: the scaler (`dev_lcd_scalar()` refuses a
  desk other than the output), POP, YUV420 input, `FEATURE` bits 4, 6,
  15, 16, 19.
- NA51068's `nvt_tve100.ko` also powers the CVBS DAC in its TV setting
  when LCD210 is the source (`vdac_setting()`); NA51103's only with plug
  detection. open_nvt_tve100 does the same per chip
  (`TVE_CVBS_DAC_ON_SETTING` in NA51068's build).
- Sofia's CVBS output (its initSD0) is LCD210 image 0 alone (YUV422, no
  sub pictures) at one buffer of the HDAL pool (0x154c4000 in that run),
  written once: 0x018 does not change per frame, so the picture is
  whatever fills that buffer (in qemu-bench nothing did: zeros, which
  YUV422 shows green).

## The vendor's internal interfaces, and ours

The vendor split (common: fbdev core and `lcd200_drv_*` API; drv:
registers through `kdrv_vout_lcd200_set(id, param, ...)` with ~30 numbered
operations; pip: everything else) is kept as three modules, but only the
`lcd200_drv_*` and `lcd200_cmn_*` names are the vendor's; drv and the fb
helpers have their own small API (`include/videoout/lcd200_hw.h`). Nothing
outside these modules used the vendor's.
