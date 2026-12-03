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
