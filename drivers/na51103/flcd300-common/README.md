# open_flcd300-common (vendor `hdal/kdrv_videoout/lcd310/flcd300-common.ko`)

The shared part of the LCD310 modules. The register logic (output timings,
formats, plane and scaler values, the mode sequence) is the header
[`lcd310_logic.h`](lcd310_logic.h), compiled into `open_flcd300-drv` and
`open_flcd300-pip` and into `tests/flcd300_test.c`. This module holds what is
shared at run time:

- `platform_chg_clk(idx, khz)` / `platform_get_clk(idx)`: the pixel clock of
  LCD310 #idx (`f0800000.lcd3`, `f0810000.lcd3`), the vendor's names;
- `/proc/flcd300` and `/proc/flcd300_1` (`flcd300_proc_root()`), and
  `/proc/flcd300/summary`.

Parameters: `vga_dac_bootlogo` (the load scripts pass 1; kept for the
summary), and, accepted and ignored, `user_clksrc`, `user_clksrc_lite`,
`ext_pinctrl_dts`, `ext_pinmux` (no external RGB/BT.1120 pins are driven),
`debug_print`, `debug_dmesg`.

The vendor's 60 exports (`ffb_*`, `lcd300_drv_*`, `platform_*`) were the
interface between its three LCD310 modules only; nothing else imports them.
The open modules use [`include/videoout/lcd310.h`](../include/videoout/lcd310.h)
instead. Registers: [docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md).
