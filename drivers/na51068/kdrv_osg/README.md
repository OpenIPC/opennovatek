# open_kdrv_osg (vendor `hdal/kdrv_videoosg/kdrv_osg.ko`, 1.02.2; 1.02.1 on AHB88N04R-LM)

The OSG engine driver (`osg@fd100000`, `"nvt,nvt_osg"`, SPI 23), which
draws graphics, masks and mosaics into YUV pictures for
[open_kflow_osg](../kflow_osg/). The engine, its registers and link lists
are NA51103's ([../../na51103/docs/osg.md](../../na51103/docs/osg.md)), and
so is the driver: `osg_main.c` / `osg_kdrv.c` here are wrappers of
[../../na51103/kdrv_osg](../../na51103/kdrv_osg/) (exports, queue, lists,
interrupt, timeout, `/dev/kdrv_osg`, `/proc/kdrv_osg`, as described in its
README). Load: `insmod open_kdrv_osg.ko` (no parameters), after
`open_kwrap`, before `open_kflow_osg`.

## What differs on NA51068

Found by running the vendor's `kdrv_osg.ko` / `kflow_osg.ko` in qemu-bench
(`nt98323`, the board tree, the OSG model with `trace=on`) and this module
with the same jobs (`tests/osg68_probe`), and diffing the link lists:

| | NA51068 | NA51103 |
|---|---|---|
| job layout (`osg_drv_ctl.h`) | the NT9832x SDK's: no DDR ids, `struct osg_drv_job_cfg` 136 bytes, `sts` at 0x7c | DDR ids, 148 bytes |
| address bits 35:32 (0x340, 0x344) | not written (32-bit; the vendor never touches them) | written 0 |
| list end command `[3:0]` | 0 | a counter |
| graphic on a 4:2:2 / 4:2:0 macroblock target | always the rotation pass through `rot_addr` (ROT 0x050, a `0x3` fire before the `0x2`), rotated or not; refused without `rot_addr` | only when rotated |
| at unload | GLB EN cleared | — |
| clock gating parameter | `osg_sw_gate` | `gating_en` |

`include/kdrv_videoosg/osg_drv_ctl.h` sets these switches
(`OSG_DRV_NO_DDR_ID`, `OSG_HAS_ADDR_H`, `OSG_LL_END_TAG`,
`OSG_MB_GRAPH_NEEDS_WORK`, `OSG_DISABLE_AT_REMOVE`) and includes NA51103's
header; the shared sources default to NA51103's behaviour. With the SDK
layout the vendor's `kflow_osg.ko` runs on this module and the vendor's
`kdrv_osg.ko` under `open_kflow_osg` (both checked in qemu).

The register writes at probe (GLB 0 / EN / 0x50003, BLEND_OPT 0x100, the
three colour-space words) are the vendor's; this driver also clears the
status register once. The DT window is 0x300 bytes; the palette at
0x300..0x33c lies in the same page, which the vendor reaches too.

## Module parameters

`fire_mode` (1 list, 0 single fire), `mod_init`, `debug_level`,
`graphic_blend_opt` (1), `graphic_drop` (0), `osg_sw_gate` (1): the
vendor's names and defaults.

## Tested

- Host: `tests/osg68_test.c` (layout, no 0x344 write, end tag, the
  macroblock-target rotation pass and its refusal without a work buffer);
  the shared logic in `../../na51103/tests/kdrv_osg_test.c`.
- qemu-bench `nt98323`/`nt98321` with the NA51068 OSG model
  (qemu-bench branch `na51068-vp-osg-models`): `tests/osg_selftest`
  (NA51103's, at 0xfd100000) passes, 113 checks; the vendor stack and
  this one given the same 135 engine jobs in 132 heads (every mask / mosaic / graphic
  variant on all six target formats, rotations, a mixed list, refused
  jobs) and 8 flow triggers end with the same job statuses and the same
  link lists, command for command, except the rotated-graphic placement
  of kflow_osg (see its README) and the work buffer's address.
- Not compared: `fire_mode=0` (no board uses it). There the vendor writes
  a wide mosaic as one job (in list mode it splits it as this driver
  does in both modes) and orders some writes differently.
