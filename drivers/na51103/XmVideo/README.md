# open_XmVideo (vendor `XmVideo.ko`)

Xiongmai's board glue for the video input chips (the AHD decoders behind
the capture ports): their reference clocks, their reset pin, and
`/dev/fvideodev`, through which user space reads and writes their
registers on the SoC's hardware I2C buses. The vendor binary is the same
on AHB80N04R-MH-V3 and NBD80N32RA-KL-V3; `/etc/loadpublic` loads it as

    insmod XmVideo.ko g_aResetGpio=2,26 g_I2C=1

after `XmGpio.ko` (the reset pin goes through `XmGpioApi_setLow/High`), so
load `open_XmCommon`, `open_XmDemux`, `open_XmGpio` first. Hardware
details: [docs/xmvideo.md](../docs/xmvideo.md). Interface:
[`include/xm/xm_video.h`](../include/xm/xm_video.h).

## Load sequence

1. `/dev/fvideodev` (misc, dynamic minor).
2. Clocks: `extclk` and `extclk2` parented to `pll9` and set to 27 MHz,
   then enabled; the drive of pads `PAD_DS` 0x368, 0x36C, 0x370, 0x374
   (P_GPIO26..29 in the 5.10 `pad.h`) set to level 1 (8 mA).
3. A placeholder I2C client at `g_Addr` on bus `g_I2C`, and on `g_I2C1`
   if that is not -1. They only tie the module to the adapters; every
   transfer uses the address user space passes.
4. Reset: the `g_aResetGpio` pin low, 10 ms, high, 10 ms.

A missing clock, bus or pin is logged and skipped; the module loads
regardless, as the vendor's does.

## Parameters

| Name | Default | |
|---|---|---|
| `g_aResetGpio` | `0,136` | reset pin as XM `group,num` (`2,26` = P_GPIO26 on the boards). The vendor default is not a valid pin. |
| `g_I2C` | 0 | bus of commands 0 and 1 |
| `g_I2C1` | -1 | bus of commands 3 and 4; -1 none |
| `g_Addr` | 0x60 | 8-bit address of the placeholder clients |
| `g_HostChipNum` | 1 | accepted and ignored: the vendor overwrites it with 1 at load |

## ioctls on /dev/fvideodev

Plain numbers, not `_IO()` codes. The argument is a `struct fvideo_reg`
`{ u32 chip_addr; u32 reg; u32 data; }` (12 bytes; only the low byte of
each field is used, `chip_addr` is the 8-bit address).

| Cmd | Name | |
|---|---|---|
| 0 | `FVIDEO_READ_REG` | read `reg` on bus `g_I2C`: write the register number, then read one byte (two messages, one transfer). `.data` = the byte, or 0xFF if the chip did not answer or the bus is missing; the ioctl still returns 0 |
| 1 | `FVIDEO_WRITE_REG` | write `reg`, `data` on bus `g_I2C`, then wait 300 µs; returns 0 even if the chip did not answer (logged) |
| 2 | `FVIDEO_WRITE_TABLE` | copies 268 bytes in and does nothing (vendor) |
| 3 | `FVIDEO_READ_REG1` | as 0, on bus `g_I2C1` |
| 4 | `FVIDEO_WRITE_REG1` | as 1, on bus `g_I2C1` |
| 5 | `FVIDEO_SPREAD_REG` | returns `.data` = 0 (vendor stub) |
| 6 | `FVIDEO_SPWRITE_REG` | does nothing (vendor stub) |

`read()` and `write()` return 0. No `/proc` entries, no exported symbols.

## Differences from the vendor module

- Unknown commands fail with `-ENOTTY` (the vendor printed a message and
  returned 0), and a bad user pointer with `-EFAULT` (vendor: -1).
- A missing I2C bus does not crash the load (the vendor passed a NULL
  adapter to `i2c_new_dummy`); commands for it read 0xFF and write
  nothing.
- `clk_get` errors are checked with `IS_ERR` (the vendor tested for NULL,
  so a missing clock went on as a pointer). Each clock is enabled once
  and released at unload; the vendor enabled `extclk` and `extclk2` twice
  each and never released them.
- Failed transfers are logged rate-limited.

## Tests

- `tests/xm_video_test.c`: command decoding (bus, operation, argument
  size), the 8-bit to 7-bit address, the write bytes, the 0xFF read
  failure value, the clock/pad plan.
- `tools/xm_video.c`: `read`, `write`, `dump` and `selftest` (every
  command once; reads of an absent chip must give 0xFF, unknown command
  and bad pointer must fail). In qemu-bench's `nt98331` (empty I2C buses)
  the selftest passes and the module loads, unloads and reloads without
  warnings; the clocks are found there. With `-M nt98331,ahd=nvp6158c`
  (the default with the AHB80N04R-MH-V3 tree) an NVP6158C answers at
  0x60 and the stock App detects it through this module
  ([docs/xmvideo.md](../docs/xmvideo.md#what-the-app-does-with-it)).
