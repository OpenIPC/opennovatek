# open_nvt_hdmi20 (vendor `hdal/kdrv_videoout/hdmi/nvt_hdmi20.ko`, NA51068)

The HDMI 1.4 transmitter behind LCD310 (`hdmi20@0`, `"nvt,hdmi_top"`,
0xFD900000, SPI 8, clock `fd900000.hdmi20`). Same controller and PHY as
NA51103's: NA51103's [open_nvt_hdmi20](../../na51103/nvt_hdmi20/)
compiled unchanged.

    insmod nvt_hdmi20.ko hdmi_vid144_support=0     # AHB80N16T-LM-V2 also passes hotplug_enable=0

- Audio: SSP 6 (`fe4c0000.ssph`, 48 kHz, played by `open_nvt_audio`) feeds
  the transmitter's I2S input; an HDMI monitor that takes LPCM gets it as
  on NA51103 ([README](../../na51103/nvt_hdmi20/README.md#audio)).
- EDID over DDC on I2C bus 3 (`hdmi_i2c_bus`, the vendor's
  `i2c_get_adapter(3)`: FTIIC010 at 0xFE360000). The vendor also slows
  that bus to 80 kHz with `ftiic010_set_clock_speed()`; here the bus keeps
  its tree speed (100 kHz).
- Parameters: all of the vendor's six (`hdmi_dbg_en`,
  `Termination_enhance`, `hdmi_vid144_support`, `hdmi_ddc_init_delay`,
  `edid_print`, `hdmi_cts_test`), plus NA51103's. `hotplug_enable` (in
  AHB80N16T-LM-V2's script) is not a parameter of either module: the
  kernel ignores it with a message.
- Exports: `platform_hdmi_config` (the vendor's) and
  `nvt_hdmitx_get_edid_info`. Not kept: the vendor's `hdmi_edid_info`,
  `hdmitx_ddc_read_byte`, `dispdev_get_hdmi_dev_obj`, `hdmicec_*` (users:
  only the vendor's own flcd300 modules; no CEC).

Tested in qemu-bench (nt98323, nt98321): the monitor's EDID read over
I2C 3 (QEMU's i2c-ddc), 12 modes, DVI sink; 720p60 and 1080p60 started
for LCD310; `/dev/hdmi20` `GET_EDID`/`GET_SVD`; unload.
