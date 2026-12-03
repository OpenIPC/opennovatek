# fvideo -> open_fvideo.ko

Xiongmai's board glue for the video input chips (NVP61xx AHD decoders
behind the capture ports) on NA51068 DVRs: their 27 MHz reference clocks,
their reset pin, and `/dev/fvideodev`, through which Sofia reads and writes
their registers on one of the SoC's FTIIC010 buses. Loaded by `vg_boot.sh`
without parameters before the capture modules (AHB80N04R-MH, AHB80N16T-LM-V2,
AHB88N04R-LM; commented out on NBD80N32RA-KL):

    insmod open_fvideo.ko

The user interface is NA51103's `XmVideo` one; the command decoding is shared
(`../../na51103/XmVideo/xm_video_cmd.h`, `include/xm/xm_video.h`). The
hardware set-up is NA51068's own.

## Per-chip set-up

Xiongmai ships two builds (`modules/fvideo.ko` on AHB80N04R-MH is a stray copy
of the first). This module picks the set-up from the board tree's
`/nvt_info/BIN_NAME` (`FW98321A` / `FW98323A`, see `include/xm/xm68_board.h`,
`include/xm/xm68_plan.h`); an unknown chip gets the NT98321 one.

| | NT98321 build (AHB80N04R-MH, AHB88N04R-LM) | NT98323 build (AHB80N16T-LM-V2) |
|---|---|---|
| decoder bus | I2C 1 | I2C 0 |
| placeholder clients (vendor) | 0x30, 0x31 | 0x30..0x33 |
| TOP EXTCLK pinmux | `\|= 0x01` (EXT0 on X_EXT0_CLK) | `\|= 0x11` (+ EXT1 on X_EXT1_CLK) |
| clocks | `ext0_clk` from `pll10`, 27 MHz | `ext0_clk`, `ext1_clk` |
| pad drive | X_EXT0_CLK 12 mA | X_EXT0_CLK, X_EXT1_CLK 12 mA |

Reset: Linux GPIO 106 (`GPIO_3(10)`, the vendor's message calls it
"GPIO2_26"), labelled `nvp61xx_rstb`: high, low for 200 µs, high, then
200 µs; the pin is released afterwards, as the vendor did.

## Parameters

| Name | Default | |
|---|---|---|
| `g_I2C` | -1 | bus of commands 0/1; -1: from the chip (1 / 0) |
| `g_I2C1` | -1 | bus of commands 3/4; -1: none |
| `g_ExtClk` | -1 | bit 0 `ext0_clk`, bit 1 `ext1_clk`; -1: from the chip |
| `g_ResetGpio` | 106 | reset GPIO; -1: no reset |

The vendor module has no parameters.

## ioctls on /dev/fvideodev

Plain numbers, argument `struct fvideo_reg { u32 chip_addr; u32 reg; u32 data; }`
(only the low bytes used, `chip_addr` 8-bit):

| Cmd | | |
|---|---|---|
| 0 | read | `.data` = the byte, 0xFF if the chip does not answer; returns 0 |
| 1 | write | then 600 µs; returns 0 even if the chip does not answer (logged) |
| 2 | write table | 268 bytes copied in, nothing done |
| 3, 4 | read/write on `g_I2C1` | none by default: reads give 0xFF, writes do nothing |
| 5 | | `.data` = 0 copied back |
| 6 | | copied in, nothing done |

`read()`/`write()` return 0. No `/proc`, no exports. The chip type Sofia logs
("CPU CHIP TYPE IS NVT98321/3") is not asked from this driver: fvideo has no
such command.

## Differences from the vendor module

- One module for both chips (the vendor: one build each).
- Transfers are serialised by a mutex; the vendor held a spinlock across
  the sleeping I2C transfers, and returned with it held when a user copy
  failed (then 1 or 2 instead of an error). Here: -EFAULT, -ENOTTY for
  unknown commands (vendor: 0).
- Commands 3/4 use `g_I2C1` (vendor: accepted and ignored, nothing copied back).
- The adapters are held, not placeholder clients (the vendor created two or
  four dummy clients into one variable and unregistered other ones at exit).
- `clk_get` errors are checked; the clocks are released at unload.

Tests: `tests/xm68_plan_test.c` (per-chip plan); NA51103's
`tests/xm_video_test.c` covers the shared decoding. Exerciser: NA51103's
`tools/xm_video` (`selftest` runs in the qemu smoke test).
