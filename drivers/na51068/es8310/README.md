# es8310 -> open_es8310.ko

The ES8310 audio codec of the NBD80N32RA-KL NVR, on an I2C bus bit-banged
over Linux GPIO 20 (SCL) and 21 (SDA), at 7-bit 0x10 or 0x11 depending on
the board's strap. Loaded without parameters (NBD only):

    insmod open_es8310.ko

The start-up sequence and its two address variants are NA51103's
(`../../na51103/XmEs8310/es8310_seq.c`): the NA51068 module writes the same
registers and values, with the same 0x10/0x11 differences and the same EQ
coefficient blocks at 0x45 and 0x59. The 4.9 kernel has no i2c-algo-bit,
so the bus is driven by the module itself (100 kHz).

## Load

TOP pinmux as the vendor module sets it: EXTCLK group cleared, I2C group
= 0x11010 (I2C1, I2C2, HDMI DDC; I2C0's pads off), SSP group `|= 0x1000`
(`g_Pinmux=0` skips this). Then register 0 at 0x10 is written 0x03 and read
back (and restored): the codec is at 0x10, else the same at 0x11. Neither:
no device (-ENODEV). The vendor assumed 0x11 without checking and always
loaded.

## Device node and ioctls

`/dev/ES8310dev`, misc. Argument `{u32 dev_addr; u32 reg; u32 value;}`
(12 bytes; `dev_addr` ignored, the detected codec is used).

| Number | | |
|---|---|---|
| 0x00004802 | init | the start-up sequence; Sofia's only call |
| 0x40044801 | write | `value` to `reg` |
| 0xc0044800 | read | the byte into `value`, structure copied back |

The vendor's numbers carry a size of 4 although 12 bytes are copied;
NA51103's numbers (0x400c4801, 0xc00c4800) are accepted too. Others: -ENOTTY
(vendor: 0). Bus errors are returned (vendor: logged, 0).

## Parameters

| Name | Default | |
|---|---|---|
| `g_Scl` | 20 | SCL GPIO |
| `g_Sda` | 21 | SDA GPIO (open drain: input for high) |
| `g_Pinmux` | 1 | set the pinmux as above |

Tests: `tests/es8310_test.c` (command numbers, sequence variants); NA51103's
`tests/xm_es8310_test.c` covers the shared sequence.
