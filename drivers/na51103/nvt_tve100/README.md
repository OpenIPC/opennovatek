# open_nvt_tve100 (vendor `hdal/kdrv_videoout/tve100/nvt_tve100.ko`)

The TV encoder and the video DACs (`tve@f0840000`, `"nvt,tve100"`): CVBS
out from the LCD210 and the VGA DAC, fed by the LCD210 or either LCD310
output. Registers: [docs/videoout-lcd210-tve.md](../docs/videoout-lcd210-tve.md).
Header: [`include/videoout/tve100.h`](../include/videoout/tve100.h).

Load after `open_lcd_codec.ko`; the boards' line is
`insmod nvt_tve100.ko vga_dac_skip_ctrl=1 hotplug_enable=0`.

## Exports

| Symbol | |
|---|---|
| `platform_video_dac_config(item, value)` | one DAC field (13 items, the NA51103 numbering); 0, -EINVAL, -ENODEV |
| `platform_get_vga_src()` | the VGA DAC's source (0 LCD210, 1/2 LCD310 output 0/1) |
| `platform_tve100_config(lcd_idx, res, mode)` | TV encoder for NTSC (res 2) or PAL (3) |

The vendor's other 16 exports (probe/remove/proc/plug-task internals) had
no users and are not exported.

## lcd_codec

Registers the vendor's nine codecs (ids are `output_type_t` values): 0
TV_NTSC, 1 TV_PAL (only on a package with CVBS, `EFUSE_ABILITY_CVBS_AVL`),
8, 11, 13, 16, 18, 19, 7 (VGA modes). `setting(videoout_dev_info_t *)`: TV
programs the encoder; VGA points the DAC at `video_out_source` and powers
it, except once when `vga_dac_skip_ctrl` is set.

## /dev/tve100

| Command | |
|---|---|
| `0xc0047401` | CVBS DAC on (1) / off (0) |
| `0xc0047402` | VGA DACs and the VGA_HS pin on (1) / off (0) |
| `0xc0047403` | VGA DAC source |

## /proc/tve100

`cvbs_det_en`, `cvbs_dac_pda`, `cvbs_dac_pdd`, `cvbs_dac_trim`,
`vga_dac_pda`, `vga_src_sel`: read the parameter, write a value to set the
parameter and the field (as the vendor's).

## Parameters

All of the vendor's 26 (`vga_dac_skip_ctrl`, `hotplug_enable`, `cvbs_*`,
`vga_dac_*`, `plug_*`, `vga_src_sel`, `cvbs_det_en`, `cvbs_time_intvl`,
`kdrv_tve_debug_level`), with the vendor's defaults.

## Differences

- DAC trims come from the e-fuse with read-modify-writes; the vendor wrote
  whole words (clearing the power bits of the VGA DACs) when the e-fuse
  read failed.
- A package without CVBS still gets the VGA DAC (the vendor's probe failed
  and left VGA unregistered).
- CVBS plug detection (only with `hotplug_enable=1`) follows the vendor's
  sequence (`plug_in_init()`, its interrupt handler and plug task): each
  tick while unplugged powers the CVBS DAC for 100 us around arming the
  firmware's plug-in check (`0x40` bit 1) and its interrupt, the handler
  powers it down again and counts; `plug_in_event_th` events make a
  plug-in (DAC on, the hardware's plug-out watch, `0x40` bit 2, and its
  interrupt armed), `plug_out_event_th` of those a plug-out. Tested in
  qemu-bench (`nvt-tve100`'s `cvbs-plugged`, which the smoke tests pull
  out and put back through `=== qom` lines): "CVBS DETECT PLUG IN / OUT".
- No `panic()` on a NULL tunnel.
