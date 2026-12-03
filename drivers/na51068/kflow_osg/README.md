# open_kflow_osg (vendor `hdal/kflow_videoosg/kflow_osg.ko`, 0.0.009; 0.0.007 on AHB88N04R-LM)

The HDAL OSD flow module: per-channel graphic and mask/mosaic windows and
colour tables from `/dev/kflow_osg`, drawn by [open_kdrv_osg](../kdrv_osg/)
into the pictures em hands it (entity `kflow_osg`, type 0x41). The flow
is NA51103's ([../../na51103/kflow_osg](../../na51103/kflow_osg/), its
README and `docs/osg.md`); `osg_main.c` here wraps it with NA51068's
driver-init ABI in front.

Load (vg_boot.sh), after `open_em`, `open_kdrv_osg`:

| Board | Parameters |
|---|---|
| AHB80N04R-MH | `max_pattern_width=1280 max_pattern_height=48 max_minor_num=32 max_win=96` |
| AHB80N16T-LM-V2 | `max_pattern_width=2560 max_pattern_height=96 max_minor_num=32 max_win=128` |
| NBD80N32RA-KL | `max_pattern_width=2560 max_pattern_height=96 max_minor_num=4 max_win=16` |
| AHB88N04R-LM | `max_pattern_width=640 max_pattern_height=24 max_minor_num=16 max_win=64` |

## /dev/kflow_osg on NA51068

The window, mask, colour-table and HW-spec commands are NA51103's, with
the same numbers and sizes (the NT9832x SDK's GPL `osg_ioctl.h`; Sofia's
HDAL uses SET/GET window, mask, palette tables and GET_HW_SPEC_INFO).
What differs, from both vendor builds (`osg_module_ioctl`,
`osg_flow_ioctl`):

- Driver init is `IOCTL_OSG_INIT_DRIVER` (0xC0204B01, the SDK's 32-byte
  `struct osg_init_drv_parameter_t`: size, idn, mem, max pattern width /
  height, max minor, target image format, max windows). There is no
  uninit command; NA51103's 0x40044BCB / 0x4BCC are unknown here. Init
  after load returns 0 and changes nothing; a size other than 32 is -1.
  `include/kflow_videoosg/osg_ioctl68.h`.
- An unknown command is -EFAULT (NA51103: -EINVAL).
- `osg_module_init()` (exported) takes the same 32-byte structure (or
  NULL); `osg_module_set()` accepts `IOCTL_OSG_INIT_DRIVER` and the SET
  commands, -1 for anything else. `osg_module_get`, `osg_module_uninit`
  as NA51103.
- GET_HW_SPEC_INFO refuses a buffer type other than the six YUV
  420/422 raster/SCE/MB ones (NA51103 takes them as 4:2:2 raster).
- SET_MULTI_WINDOW / SET_MULTI_MASK store the windows as given, as the
  vendor: an enabled window past `max_win` is kept and never drawn, one
  without a size or graphic fails alone when drawn (NA51103 refuses the
  whole set). The fd, count and `max_win` checks stay.

## Drawing

As NA51103 (one engine head per em job, masks and mosaics before
graphics), with the vendor's NA51068 order and buffers:

- windows are drawn from the highest index down (the vendor's draw-index
  table), NA51103 from the lowest up;
- a graphic on a macroblock picture carries the rotation work buffer even
  unrotated (the engine's rotation pass, see kdrv_osg); without the buffer
  the window is not drawn;
- the work buffer (`max_pattern_width` × `max_pattern_height` of
  `target_img_fmt`, 480 KiB on the NVR/16-channel boards) comes from
  `dma_alloc_coherent()`, as the vendor's: the boards' trees have no CMA
  area for `vos_mem_alloc_contiguous()`.

## Parameters

The vendor's: `mod_init`, `debug_level`, `max_win` (384),
`target_img_fmt` (0), `max_minor_num` (64), `max_pattern_width` (720),
`max_pattern_height` (480), `mem`, `idn`, `max_total_cam_ch`,
`ioctl_workbuf_graph` / `ioctl_workbuf_mask` (3, 0.0.009 only; accepted,
not used). Also accepted (NA51103's): `max_chip_num`, `max_eng_num`,
`workbuf_num`, `max_ctl_job_num`, `max_vg_job_num`.

## Vendor behaviour not copied

Rotated graphics (em jobs with a direction, on macroblock pictures) aligned
to a right / bottom edge or centred: the vendor offsets them by the
unrotated width / height and centres on the picture's width instead of
its height (e.g. a 64×32 top-left window at (32, 400), 90°: vendor x 1456,
here 1488 = 1920 − 400 − 32, flush with the edge). This module places
them as NA51103's does (a corner that stays at the target's top-left,
e.g. top-right at 270°, and all unrotated placement match the vendor).

## Tested

- Host: `tests/osg68_test.c` (init structure and conversion, known
  commands, HW-spec types, unchecked window sets, macroblock work buffer).
- `tools/osg68`: the /dev/kflow_osg checks (29) pass on this module and on
  the vendor's; `osg68 spec` (429 operation × type × mosaic × y cases)
  answers identically on both.
- qemu-bench: `tests/osg_selftest` through em and usr_proc; the vendor
  comparison in kdrv_osg/README.md (flow triggers on 4:2:0 / 4:2:2 raster,
  4:2:0 SCE and macroblock pictures, three rotations, the drawing order);
  load / selftest / unload with each board's parameters on `nt98323`
  (AHB80N16T-LM-V2, NBD80N32RA-KL) and `nt98321` (AHB80N04R-MH,
  AHB88N04R-LM).
