# Video input chip glue (XmVideo)

What the vendor `XmVideo.ko` (8 KB, identical on AHB80N04R-MH-V3 and
NBD80N32RA-KL-V3, built for Xiongmai's 4.19.148 kernel) does with the
hardware, worked out from the binary. The open driver is
[`../XmVideo`](../XmVideo).

## Reference clocks

For host chip 0 the module walks four (clock, pad) pairs:

| Step | Clock | Parent, rate | Pad (`PAD_DS`) | Drive |
|---|---|---|---|---|
| 0 | `extclk` | `pll9`, 27 000 000 Hz | 0x368 | level 1 |
| 1 | `extclk2` | `pll9`, 27 MHz | 0x36C | level 1 |
| 2 | `extclk` | `pll9`, 27 MHz | 0x370 | level 1 |
| 3 | `extclk2` | `pll9`, 27 MHz | 0x374 | level 1 |

Clocks are looked up by name (`clk_get(NULL, name)`); each is reparented,
set to 27 MHz, prepared and enabled. In the board tree `extclk` is an
`nvt,nvt-clk-mux` in CG with its mux at 0x24 [1:0], divider at 0x54
[4:0] and gate at 0x80 bit 12, current rate 27 MHz (U-Boot leaves it
running). `PAD_DS` values are `PAD_REG_TO_BASE(reg) + 4·pin`: 0x368..0x374
are P_GPIO26..29 in the 5.10 `plat-na51103_a32/pad.h` (4 bits a pin from
PAD + 0x60: PAD + 0x6C bits 8..23). Level 1 is 8 mA.

## I2C

Two hardware I2C buses, `g_I2C` (the boards pass 1) and optionally
`g_I2C1`. The module registers a dummy client at `g_Addr >> 1` (0x30 by
default) on each only to hold the adapter. Requests carry their own 8-bit
chip address:

- read: `S addr·W reg  Sr addr·R data P` (one `i2c_transfer`, two
  messages); a failed transfer reads as 0xFF;
- write: `S addr·W reg data P`, then a 300 µs delay.

Register numbers are 8 bits.

## Reset

`XmGpioApi_setLow("xmvideo_reset", group, num, 0)`, 10 ms,
`XmGpioApi_setHigh(...)`, 10 ms. The boards pass `g_aResetGpio=2,26`
(P_GPIO26, Linux GPIO 0x40 + 26).

## Unused commands

`FVIDEO_WRITE_TABLE` (2) copies a 268-byte block in and ignores it;
`FVIDEO_SPREAD_REG` (5) returns 0 in `.data`; `FVIDEO_SPWRITE_REG` (6)
does nothing. They look like hooks for an SPI-attached chip that this
build does not have.

## What the App does with it

The AHB80N04R-MH-V3 App links Xiongmai's AD driver (libfvideo, built
19 May 2026) statically; it is the Nextchip / Techpoint driver of the
XM8520D Sofia. Everything goes through commands 0 and 1 (bus `g_I2C`),
8-bit chip addresses:

1. Techpoint at 0x88: write 0x40 = 0 (page), read 0xFF and 0xFD;
   `0xFF << 8 | 0xFD` = 0x3000 TP2830, 0x3100 TP2831, 0x3600 / 0x3601
   TP2836 / TP2836B, 0x3700 / 0x3701 TP2837 / TP2837B.
2. Otherwise Nextchip at 0x60, 0x62 .. 0x6E (four channels a chip, up
   to eight chips): write 0xFF = 0 (bank), read 0xF4; 0xA0 NVP6158C,
   0xA1 NVP6158, 0xC0 NVP6168C, 0xC1 NVP6168.

With no answer (`Fvideo_Set_Register: Register operation to default
error`) the driver table stays empty and the App calls a NULL pointer.
After detection the NVP driver polls, per channel: bank 0 0xA8 (no-video
mask, a bit per channel), bank 0x13 0xF0 + ch (the detected format code,
e.g. 0x31 AHD 1080p25, 0x30 1080p30, 0x21 720p25, 0x00 / 0x10 CVBS
NTSC / PAL) and bank 5 + ch 0xF0..0xF5 (the code again and line counts);
bank 1 0xC0 + 2 * port sets each output port's channel time slots. The
number of channels it sets up comes from Xiongmai's crypto HWID
(libXMcrypto `get_dvr_hwinfo` 129), which libXMcrypto reads from the SPI
NOR (the `boot` mtd partition at `/sbin/envext` / 2 - 0x400 = 0x2FC00;
`boot` starts at flash 0x10000 in the board's layout, so flash
0x3FC00), not from the chip. The firmware names neither family; the
AHB80N04R-MH-V3 carries an NVP6158C (confirmed by the board's owner).

qemu-bench's `nt98331` models the receiver (`ahd=`, an NVP6158C by
default with the board's tree; `docs/novatek.md`, "AHD receiver").
