# XmEs8310 -> open_XmEs8310.ko

ES8310 audio codec on a bit-banged I2C bus (two GPIOs), at 7-bit address
0x10 or 0x11 depending on the board. Loaded with no parameters on the
NBD80N32RA-KL-V3 NVR. Bus details, detection and the full start-up sequence
are in
[../docs/board-peripherals.md](../docs/board-peripherals.md#es8310-audio-codec-xmes8310).

The bus is registered as an i2c-algo-bit adapter named `xm_es8310 gpio-i2c`
(so it also shows up as `/dev/i2c-N`); the GPIOs are requested only for the
duration of each transfer. algo-bit warns at load that SCL cannot be read
back (no clock stretching), which is how the vendor bus worked too.

## Device node

`/dev/xm_es8310`, misc device, dynamic minor. The module does not load if
no codec answers at 0x10 or 0x11; Sofia checks for the node with
`access()` first and treats a missing one as "no codec".

## ioctls

Structure (`include/xm/xm_es8310.h`), 12 bytes:

    struct xm_es8310_reg {
        __u32 dev_addr;   /* ignored: the detected codec is always used */
        __u32 reg;        /* low byte used */
        __u32 value;      /* low byte used */
    };

| Number | Name | Argument | Action |
|---|---|---|---|
| 0x00004802 | `XM_ES8310_INIT` (`_IO('H', 2)`) | none | run the start-up sequence; the only call Sofia makes |
| 0x400c4801 / 0x40084801 | `XM_ES8310_WRITE_REG` (`_IOW('H', 1, 12 / 8)`) | `struct xm_es8310_reg *` | write `value` to `reg` |
| 0xc00c4800 / 0xc0084800 | `XM_ES8310_READ_REG` (`_IOWR('H', 0, 12 / 8)`) | `struct xm_es8310_reg *` | read `reg` into the low byte of `value`, copy the structure back |

Two numbers: AArch32 / AArch64. The AArch64 vendor module compares
against 0x40084801 / 0xc0084800 (size field 8) but still copies the
12-byte structure; the 64-bit App only issues `XM_ES8310_INIT`.

Others return `-ENOTTY` (the vendor returned -1). I2C errors are returned
(`-ENXIO`/`-EIO`); the vendor ignored them and returned 0.

32-bit callers on the AArch64 kernel (compat_ioctl): 0xc00c4800 /
0x400c4801 (the AArch32 numbers) map to the register ioctls, INIT passes
through; the structure is the same.

## Module parameters

| Name | Default | Meaning |
|---|---|---|
| `g_aEs8310SCL` | 2,8 (P_GPIO8, GPIO 72) | clock pin as group,num |
| `g_aEs8310SDA` | 2,9 (P_GPIO9, GPIO 73) | data pin as group,num |

## Exported symbols

None.

## Tool

`tools/xm_es8310 init | read REG | write REG VAL | dump`.
