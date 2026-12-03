# open_flcd200-common (vendor `hdal/kdrv_videoout/lcd210/flcd200-common.ko`)

The shared part of the LCD210 stack (see [flcd200-pip](../flcd200-pip/)
and [docs/videoout-lcd210-tve.md](../docs/videoout-lcd210-tve.md)):

- The vendor's `lcd200_cmn_register_ops` / `lcd200_cmn_deregister_ops`
  and the 28 `lcd200_drv_*` calls (`include/videoout/lcd200.h`), forwarded
  to the ops open_flcd200-pip registers (-ENODEV without them).
- Framebuffer devices over memory the pip provides (`ffb200_*`,
  `include/videoout/lcd200_hw.h`): fixed geometry and format (set by the
  pip from SET_MP_INIT / SET_INFMT), y panning across `fbN_num` buffers,
  write-combined `mmap`, the pip's LCD200_IOC_* ioctls. On a kernel
  without `CONFIG_FB` (the SDK's NA51103 config has none) the planes work
  without `/dev/fbN`.
- `/proc/flcd200/` (the other modules add their files),
  `/proc/flcd200_cmn/gui_info` and `/proc/flcd200_cmn/vg_info`: the
  vendor's "lcd summary information(new)" line per display, filled by the
  pip through `flcd200_register_lcdinfo()` ([`vg_lcdinfo.h`](../include/videoout/vg_lcdinfo.h));
  open_vpd reads it into the platform info on `VPD_ENV_UPDATE`.

Parameters: `debug200_print`, `debug_dmesg`, `ext_pinctrl_dts`,
`ext_pinmux` (accepted; the LCD210 outputs need no pinmux on these boards).

Not kept from the vendor (no users outside the LCD210 modules): `ffb200_*`
under the vendor's signatures, `dbg200_*`, `platform200_*`,
`proc200_register_lcdinfo` (as `flcd200_register_lcdinfo`), `flcd200_cmn_proc`.
