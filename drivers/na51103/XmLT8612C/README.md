# XmLT8612C -> open_XmLT8612C.ko

HDMI input path: a Lontium LT8619C HDMI receiver (despite the module
name) with a BT.1120 16-bit output, followed by an NVP6201 encoder, both
on one GPIO-I2C bus (GPIO2_8 SCL, GPIO2_9 SDA, standard speed) of
open_XmGpioI2c. LT8619C at 8-bit 0x64, NVP6201 at `nvp_I2CADR` (0x66).
The vendor module is the same on the AHB and NBD boards; the load scripts
of the dumps do not load it, Sofia only opens the device.

Sequences, register meanings and the EDID:
[../docs/board-peripherals.md](../docs/board-peripherals.md#lt8619c-hdmi-receiver-and-nvp6201-xmlt8612c).

- Device: `/dev/xmlt8612c` (misc, dynamic minor). The load fails with
  -ENODEV if the chip ID (0x16 0x04) does not read back (the vendor loaded
  without creating the device).
- Depends on: open_XmGpioI2c, open_XmGpio.
- `/proc`: none. Kernel threads: none.

## Load

NVP6201 reset low (stays low), LT8619C reset pulse, chip ID check, EDID
(1080p30 preferred) and HDCP key load, receiver/BT.1120 set-up, I2S
2-channel audio, then the device is created.

## ioctls

| Number | Argument | Action |
|---|---|---|
| 1 (`XM_LT8612C_INIT`, plain number) | none | check the HDMI input (clock, PLL, H-sync, AVI), program colour-space converter and BT.1120 timing, release the NVP6201 reset and run its start-up (format 0); returns 0 also without a source |

Sofia issues it once ("init /dev/xmlt8612c ioctl 0x1"). Others: -ENOTTY.
What was detected goes to the kernel log.

## Module parameters

| Name | Default | Meaning |
|---|---|---|
| `nvp_I2CADR` | 0x66 | NVP6201 8-bit address (vendor parameter) |
| `g_aLtReset` | 2,2 | LT8619C reset pin (new; vendor: hard-wired Linux GPIO 0x42) |
| `g_aNvpReset` | 3,12 | NVP6201 reset pin (new; vendor: hard-wired Linux GPIO 0x6c) |

## Differences from the vendor module

- Reset pins go through open_XmGpio one-shot outputs instead of raw
  `gpio_request()`; the I2C bus is released on unload (the vendor kept it).
- After the H-sync stability test the AVI registers are read on page 0x80
  (the vendor read them on whatever page was selected, 0x60 in that path).
- The input summary is printed on every ioctl with a stable input (the
  vendor printed it on every third).
- The EDID is stored already patched (vendor patched it at load).
- No `read`/`write` file operations (the vendor's returned 0).

Tests: `tests/xm_lt8612c_test.c` (EDID checksums and preferred timing,
BT.1120 timing for progressive/interlaced HDMI and DVI inputs, CSC values,
NVP6201 sequences). Exerciser: `tools/xm_lt8612c.c`.
