# XmDs18b20 -> open_XmDs18b20.ko

One DS18B20 temperature sensor on a 1-Wire line driven by a GPIO, by
default E_GPIO13 (GPIO 109), the pin hard-wired in the vendor module. The
reference boards' `/etc/loadpublic` does not load it and their Sofia does
not open the device, so it is for boards that do. Protocol and timing are in
[../docs/board-peripherals.md](../docs/board-peripherals.md#ds18b20-temperature-sensor-xmds18b20).

## Device node

`/dev/XmDs18b20`, misc device, dynamic minor. It is created even when no
sensor answers at load (as the vendor did); reads then fail.

## ioctls

| Number | Name | Argument |
|---|---|---|
| 1 | `XM_DS18B20_GET_TEMP` | `short *` (out): whole degrees Celsius, rounded toward zero |

The number is a plain 1, not an `_IOR()` code (`include/xm/xm_ds18b20.h`).
Errors: `-ENODEV` no presence pulse, `-EIO` scratchpad CRC wrong three
times, `-EFAULT` bad pointer, `-ENOTTY` other commands (the vendor ignored
those and returned 0).

A call returns the result of the conversion started by the previous call
(or at load), waiting for it to finish if needed (up to 750 ms at 12 bits),
and starts the next one. The vendor read the scratchpad 10 ms after
starting a conversion, without CRC, so it always returned the previous
result and +85 degC on the first call after power-up.

The vendor's `read`/`write` file operations (which returned 0) are not
provided.

## Module parameters

| Name | Default | Meaning |
|---|---|---|
| `g_aDQ` | 3,13 (E_GPIO13, GPIO 109) | 1-Wire data pin as group,num. Not in the vendor module. |

## Exported symbols

None.

## Not implemented

- Several sensors on one line (ROM search / Match ROM): the vendor used
  Skip ROM only.
- Parasitic power (strong pull-up during conversion).

## Tool

`tools/xm_ds18b20 [-n COUNT] [-i SECONDS]`.
