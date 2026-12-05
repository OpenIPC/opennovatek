# XmPse -> open_XmPse.ko

8-port PoE PSE controller of the AHB80N04R-MH-V3 DVR (PoE variants): an
IP808AR or a TME7628R at 8-bit I2C address 0xe8 on a GPIO-I2C bus of
open_XmGpioI2c, reset on GPIO1_3. libXmDvr.so (`xmdvr_poe_i2c.c`) drives
it: port map and version at init, port power on/off, and a thread that
parses `/proc/pseinfo` every second.

Register maps, state tables and the exact /proc format:
[../docs/board-peripherals.md](../docs/board-peripherals.md#poe-pse-controller-xmpse).

- Device: `/dev/xm_pse` (misc, dynamic minor).
- `/proc/pseinfo` (0444): one line per logical port,
  `P:%d S:%d<%d> T:%dmc V:%dmv I:%duA W:%lluuW` (port 1-based, status
  class, raw state, m°C, mV, uA, uW).
- Kernel thread `Ip808ar_PseTask` or `Tme7628r_PseTask` (vendor names): polls the 8 ports (100 ms apart, 1 s between
  rounds), applies power requests, resets/reconfigures the chip after
  repeated I2C error states or on request. Stopped with `kthread_stop()`
  on unload.
- The load fails with -ENODEV if neither chip answers.
- Depends on: open_XmGpioI2c, open_XmGpio.

## Module parameters

| Name | Default | Meaning |
|---|---|---|
| `g_aSCL` | 2,8 | I2C clock pin |
| `g_aSDA` | 2,9 | I2C data pin |
| `g_aRest` | 1,3 | chip reset pin |
| `g_addr` | 0 | 8-bit address 0x10..0xee; 0 = chip default 0xe8 |

## ioctls (magic 'P', `include/xm/xm_pse.h`)

| Number | Name | Argument | Action |
|---|---|---|---|
| 0xc0185000 / 0xc0205000 | `XM_PSE_REG_READ` | `struct xm_pse_reg` | read len (1..4096) bytes from dev/page/reg; struct copied back |
| 0x40185001 / 0x40205001 | `XM_PSE_REG_WRITE` | `struct xm_pse_reg` | write |
| 0x40085002 / 0x40105002 | `XM_PSE_SET_PORT_MAP` | `{u32 count; u32 *ports}` | logical -> physical map, 1..8 distinct ports < 8 |
| 0x801c5003 | `XM_PSE_GET_VERSION` | `{u32 year, month, day, hour, min, sec, hw_rev}` | driver date (fixed 2026-12-02 00:00:00) and chip revision |
| 0x40085004 | `XM_PSE_SET_PORT_POWER` | `{u32 port; u32 on}` | logical port on/off; IP808AR only in manual mode (-EPERM) |
| 0x00005005 | `XM_PSE_RESET` | none | ask the thread to reset and reconfigure the chip |

    struct xm_pse_reg {          /* 0x18 / 0x20 */
        u32 dev_addr;             0x00        low byte
        u32 page;                 0x04        IP808AR page 0/1, TME7628R ignored
        u32 reg;                  0x08
        u8 *data;                 0x0c / 0x10 user buffer
        u32 len;                  0x10 / 0x18
        u32 reserved;             0x14 / 0x1c
    };

Others: -ENOTTY. Errors are negative errno. Two numbers: AArch32 (the
vendor module) / AArch64; no AArch64 XmPse.ko exists (the 64-bit NBD
firmware does not ship one), so the AArch64 numbers are the structures'
natural LP64 layout (pointers 8 bytes), not checked against a vendor
build.

32-bit callers on the AArch64 kernel (compat_ioctl): REG_READ / REG_WRITE
/ SET_PORT_MAP are translated from the AArch32 layouts above; GET_VERSION,
SET_PORT_POWER and RESET pass through.

## Differences from the vendor module

- Register sequences run under a mutex, so raw register ioctls cannot
  switch the IP808AR page under the thread.
- The port map is validated before it replaces the old one (the vendor
  cleared it first); power requests for logical ports beyond the map count
  are -EINVAL.
- TME7628R: the I2C-error counter counts error states and is cleared by a
  good state of a powered port (the vendor cleared it on every powered
  port, so its reset trigger hardly ever fired); IP808AR as the vendor.
- Negative IP808AR port voltages give 0 W (vendor: unsigned wrap).
- One reset at load (the vendor reset again inside its chip init).
- The version date is a fixed driver date instead of `__DATE__`.
- `/proc/pseinfo` is 0444 (vendor 0666, but not writable either).

Tests: `tests/xm_pse_test.c` (conversions, TME7628R state decoder on a
fake register file, classes, port control fields, power, port map checks,
/proc line parsed with libXmDvr's sscanf format). Exerciser:
`tools/xm_pse.c`.
