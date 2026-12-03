# open_flcd300-pip (vendor `hdal/kflow_videoout/lcd310/flcd300-pip.ko`)

LCD310 #0 as user space sees it. Load after `open_flcd300-drv.ko`, with
`gui_ddr=0 suspend_state=1` as `Load_NT98331` does.

- `/dev/hdal_lcd300_0`: the HDAL's module parameters.
- `/dev/fb0`, `/dev/fb1`, `/dev/fb2`: the three planes (video, GUI, cursor as
  the NVR firmware uses them) with the `LCD300_IOC_*` ioctls. Needs
  `CONFIG_FB` in the kernel (the OpenIPC NA51103 config has none yet: then
  there are no `/dev/fbN`, everything else works).
  Numbering, as the vendor's: the HDAL in App takes `/dev/fb0` as LCD310's
  first plane and `/dev/fb3` as LCD210's (its strings "/dev/fb0",
  "/dev/fb3", "/dev/fb%d" for the plane offset), and the XM GUI draws into
  `/dev/fb1`. As the vendor's, with `suspend_state=1` the framebuffers
  come with `LCD300_IOC_SET_MP_INIT` and go with `SET_MP_UNINIT` (with 0:
  at load): libhdal's `HD_VIDEOOUT_PARAM_DEV_CONFIG` refuses ("already")
  while `/dev/fb0` exists, and waits for it after the mode. The App sets
  LCD310 up first, so they are fb0..fb2 and LCD210's fb3..fb5.
- the em display entity `lcd0vg` (type 0x60, one chip/engine/minor): the
  HDAL's video frames on plane 0.
- the outputs: the HDMI and VGA codecs through `open_lcd_codec`.

ABI: [`include/videoout/lcd300.h`](../include/videoout/lcd300.h) (numbers and
layouts of the vendor's handlers, checked against the codes App uses);
registers: [docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md).

## /dev/hdal_lcd300_0

| ioctl | number | |
|---|---|---|
| `LCD300_IOC_SET_MP_INIT` | `0x40D06723` | `struct lcd300_mp` (208 bytes): desktop (`indim`), output (`otype`), per plane the memory (`buf_paddr`, `buf_len`, the caller's) and its size; sets the mode, the planes, the encoders; any failure `-EFAULT` as the vendor's |
| `LCD300_IOC_SET_MP_UNINIT` | `0x40046724` | outputs off |
| `LCD300_IOC_GET_MP` | `0x80D06725` | the last MP_INIT |
| `LCD300_IOC_GET_MP_INIT_DONE` | `0x80046726` | `int` |
| `LCD300_IOC_SET_CLK` | `0xC0046736` | `int` kHz: the pixel clock; the rate set comes back |
| `LCD300_IOC_GET_CLK` | `0x80046737` | `int` kHz |

Unknown commands return 0, as the vendor's.

## /dev/fbN ioctls

Implemented: `GET_EDID` (the monitor's modes as `lcd300_otype`s, from
`open_nvt_hdmi20`), `GET_FBPADDR`, `GET/SET_INDIM_OTYPE`, `SET_IOCURSOR`
(cursor plane position, `x << 16 | y`), `SET_COLOR_KEY`, `GET/SET_INFMT`,
`GET/SET_ALPHA_ARGB1555`, `GET/SET_PLANE_STATE`, `GET/SET_LAYER_MAPPING`,
`GET/SET_BLENDING`, `GET_INFO`, `SET_DISPDEV` (HDMI and/or VGA),
`GET/SET_CHSCALE` (a plane's source size and window), `SET_VGADAC_STATE`,
`GET_DEVICE_CAPABILITY` (the HDMI EDID table).
Accepted, kept, not applied: `GET/SET_IQ`, `SET_HUESAT`, `SET_YGAMMA`,
`SET_EDID`, the RLE refresh calls, `SET_PALETTE`, `SET_FHD_WB` (the FHD
write-back of the HD picture into a buffer for the SD output, which the
vendor passes to the LCD310 and the AHB80N04R-MH-V3 App sets at start;
`GET_FHD_WB` returns what was set); `GET_HUESAT`, `GET_YGAMMA`,
`GET_WBADDR_EX` return zeros.
Refused (`-EOPNOTSUPP`): the other write-back calls (`SET_WRITEBACK`,
`SET_WBADDR_EX`, 52, 53, 56). Other `'g'` numbers: `-ENOTTY`.
Standard fbdev: `FBIOGET/PUT_VSCREENINFO` (16 bpp ARGB1555/RGB565, 32 bpp
ARGB8888/RGB888; the plane follows), `FBIOPAN_DISPLAY` (y), blanking (plane
off), `mmap` of the plane's memory.

## The display entity

A job's frame (`in_buf.buf[0]`, properties `ID_SRC_FMT` 0x10 YUV 4:2:0 or
0x20 YUV 4:2:2, `ID_SRC_BG_DIM`, `ID_SRC_DIM`, `ID_SRC_XY`, window 0x600 /
0x601 or `ID_DST_DIM`) goes on plane 0 at the next frame end; the job
finishes when the screen shows the next one (so its buffer is not reused while
it is scanned out); jobs queued faster than the frame rate finish without being
shown; `stop` takes the plane off and finishes everything. Compressed (SCE)
frames fail.

## Parameters

`suspend_state` (1: wait for the HDAL, keep U-Boot's logo; 0: start at once
with `desk_res` / `output_type` and memory of its own for the GUI plane — a
plain framebuffer without the HDAL), `desk_res` (`enum lcd300_indim`, 5 =
720p), `output_type` (`enum lcd300_otype`, 14 = HDMI 1080p60), `gui_bpp` (16
or 32), `fb1_pan_display`, `not_clean_screen`, `lcdc_freeze`; accepted:
`gui_ddr`.

## /proc/flcd300/pip

Mode, outputs, each plane's state and memory, the entity's counters.

## Differences from the vendor module

- The planes' memory without the HDAL (`suspend_state=0`) comes from
  `dma_alloc_coherent()`: with no CMA area a 1080p 16-bit GUI (4 MiB) does not
  fit in one allocation (the default desktop is 720p).
- No write-back, RLE, palette, frame-rate conversion, twin monitor, LCD310 #1
  (`flcd300_1` has no pip), IQ registers.
- Tested in qemu-bench (`tests/flcd300_selftest`, `tools/flcd300`): modes,
  colour bars on the GUI plane scaled to the desktop, a 4:2:0 frame through em
  on plane 0, the ioctls. qemu-bench draws planes 1:1 and ignores the
  scalers and positions, so those are checked only on the host.
