# open_flcd300-common (vendor `hdal/kdrv_videoout/lcd310/flcd300-common.ko`, NA51068)

LCD310 (`lcd300@fda00000`, `"nvt,lcd300"`, SPI 10, clock
`fda00000.lcd310`): NA51068 has one, the same block as NA51103's.
NA51068's vendor stack has no `flcd300-drv.ko`: the controller code is in
`flcd300-common.ko` (1.1.20). This module is therefore NA51103's
[open_flcd300-common](../../na51103/flcd300-common/) **and**
[open_flcd300-drv](../../na51103/flcd300-drv/) in one object
(`flcd300_common.c` includes both and starts them in that order):

- `platform_chg_clk()` / `platform_get_clk()`, `/proc/flcd300`
  (`summary`, `lcdc_state`, the IQ files), `/proc/flcd300_1` (empty);
- the controller interface `lcd310_*` for open_flcd300-pip
  (`include/videoout/lcd310.h`).

    insmod flcd300-common.ko

Parameters: the vendor's five (`debug_dmesg`, `debug_print`,
`user_clksrc`, `ext_pinctrl_dts`, `ext_pinmux`: accepted), NA51103's
others. The vendor's 58 exports (`ffb_*`, `lcd300_drv_*`, `platform_*`)
were the interface to its own flcd300-pip only: not kept.

NA51068-specific: the clock name (the device is `fda00000.lcd300`, its
clock `fda00000.lcd310`), through the `LCD310_CLK_NAMES` /
`LCD310_CLK_NAME` defaults in the shared files.
