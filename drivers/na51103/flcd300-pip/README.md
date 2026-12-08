# open_flcd300-pip (vendor `hdal/kflow_videoout/lcd310/flcd300-pip.ko`)

LCD310 #0 as user space sees it. Load after `open_flcd300-drv.ko`, with
`gui_ddr=0 suspend_state=1` as `Load_NT98331` does.

- `/dev/hdal_lcd300_0`: the HDAL's module parameters.
- `/dev/fb0`, `/dev/fb1`, `/dev/fb2`: the three planes (video, GUI, cursor as
  the NVR firmware uses them) with the `LCD300_IOC_*` ioctls. Needs
  `CONFIG_FB` in the kernel (the OpenIPC nt98331 / nt98332 kernels have it
  since firmware #3068; without it there are no `/dev/fbN`, everything
  else works).
  Numbering, as the vendor's: the HDAL in App takes `/dev/fb0` as LCD310's
  first plane and `/dev/fb3` as LCD210's (its strings "/dev/fb0",
  "/dev/fb3", "/dev/fb%d" for the plane offset), and the XM GUI draws into
  `/dev/fb1`. As the vendor's, with `suspend_state=1` the framebuffers
  come with `LCD300_IOC_SET_MP_INIT` and go with `SET_MP_UNINIT` (with 0:
  at load): libhdal's `HD_VIDEOOUT_PARAM_DEV_CONFIG` refuses ("already")
  while `/dev/fb0` exists, and waits for it after the mode. The App sets
  LCD310 up first, so they are fb0..fb2 and LCD210's fb3..fb5.
- the em display entity `lcd0vg` (type 0x60, one chip/engine/minor): the
  HDAL's video frames on plane 0, and the display's frame clock for gs
  (`register_clock`; each frame end goes to it with `video_process_tick`
  once the frames the screen let go are handed back, as the vendor's
  `lcdvg_process_job`; `/proc/flcd300/pip` shows `clock on|off ticks N`).
- the outputs: the HDMI and VGA codecs through `open_lcd_codec`.

ABI: [`include/videoout/lcd300.h`](../include/videoout/lcd300.h) (numbers and
layouts of the vendor's handlers, checked against the codes App uses; in
AArch64 those of the vendor's AArch64 build, 2.1.31, whose `unsigned long`
physical addresses widen `struct lcd300_mp` to 272 bytes, the write-back
structures to 40 / 56 / 48 / 96, and the cursor's `struct fb_cursor` to 104);
32-bit callers of the AArch64 kernel (CONFIG_COMPAT) use the AArch32 numbers
and layouts: `/dev/hdal_lcd300_0`'s compat handler converts `struct lcd300_mp`
(208 bytes) both ways, the framebuffers' `fb_compat_ioctl` converts the
write-back structures (`SET_WRITEBACK`, `GET/SET_FHD_WB`, `GET/SET_WBADDR_EX`,
`WB_52`, `WB_53`), the 72-byte `struct fb_cursor` of `SET_IOCURSOR` and copies
4 bytes for `GET_FBPADDR`; every other command is laid out alike and passed on
(`struct lcd300_*32` in the header);
registers: [docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md).

## /dev/hdal_lcd300_0

| ioctl | number | |
|---|---|---|
| `LCD300_IOC_SET_MP_INIT` | `0x40D06723` (AArch64 `0x41106723`) | `struct lcd300_mp` (208 / 272 bytes): desktop (`indim`), output (`otype`), per plane the memory (`buf_paddr`, `buf_len`, the caller's) and its size; sets the mode, the planes, the encoders; any failure `-EFAULT` as the vendor's |
| `LCD300_IOC_SET_MP_UNINIT` | `0x40046724` | outputs off |
| `LCD300_IOC_GET_MP` | `0x80D06725` (AArch64 `0x81106725`) | the last MP_INIT |
| `LCD300_IOC_GET_MP_INIT_DONE` | `0x80046726` | `int` |
| `LCD300_IOC_SET_CLK` | `0xC0046736` | `int` kHz: the pixel clock; the rate set comes back |
| `LCD300_IOC_GET_CLK` | `0x80046737` | `int` kHz |

Unknown commands return 0, as the vendor's.

## /dev/fbN ioctls

Implemented: `GET_EDID` (the monitor's modes as `lcd300_otype`s, from
`open_nvt_hdmi20`), `GET_FBPADDR` (an `unsigned long`, 8 bytes in AArch64,
under the 4-byte number, as the vendor's), `GET/SET_INDIM_OTYPE`, `SET_IOCURSOR`
(the hardware cursor, as the vendor's: the argument is a pointer to the
kernel's `struct fb_cursor`, `struct lcd300_fb_cursor`, 72 / 104 bytes; `FB_CUR_SETPOS`
places it, `SETCMAP` sets up to 15 colours, `SETIMAGE` / `SETSHAPE` load
a 64x64 4-bit image and mask, `enable` shows it -- Sofia moves and shows
it this way; NA51068 scales the place by the output scaler's ratio, as
its vendor), `SET_COLOR_KEY`, `GET/SET_INFMT`,
`GET/SET_ALPHA_ARGB1555`, `GET/SET_PLANE_STATE`, `GET/SET_LAYER_MAPPING`,
`GET/SET_BLENDING`, `GET_INFO`, `SET_DISPDEV` (HDMI and/or VGA),
`GET/SET_CHSCALE` (a plane's source size and window), `SET_VGADAC_STATE`,
`GET_DEVICE_CAPABILITY` (the HDMI EDID table), `SET_SCALEOUT` (`0x4014673D`,
the AArch64 vendor's 2.1.31, which the 64-bit App calls: the desktop in an
x, y, w, h window of the screen for `lcd_idx` 0; kept, not applied -- the
output shows the whole desktop).
The write-back (`flcd300_wb.c`, [docs](../docs/videoout-lcd310-hdmi.md#write-back)):
`SET_FHD_WB` / `GET_FHD_WB` (one 4:2:2 buffer; the AHB80N04R-MH-V3 App
sets it at start for its SD output), `SET_WRITEBACK` (XM's 52 bytes, 4:2:2
or 4:2:0; NA51068's 16 bytes), `SET_WBADDR_EX` / `GET_WBADDR_EX` (the ring
LCD210 shows, with open_flcd200-pip's `SET_WBADDR_EX`): LCD310 writes the
desktop, scaled by its second output scaler, into the buffer once a
frame. Exported for kernel users: `flcd300_set_writeback()`,
`flcd300_set_wbaddr_ex()`, `flcd300_wb_frames()` (`videoout/lcd310.h`).
Plane 0's colour blocks, as the vendor's (open_flcd300-drv applies them):
`GET/SET_IQ` (brightness, contrast enhancement, sharpness, contrast and
its mode, hue / saturation of six sectors; the vendor's SET_IQ always
turned sharpness off, a bug not kept), `GET/SET_HUESAT` (the six
saturations), `GET/SET_YGAMMA` (the curve: 16 `split << 8 | index`, 32
12-bit points); out of range: `-EINVAL`. Accepted, not applied:
`SET_EDID`, the RLE refresh calls, `SET_PALETTE`.
XM's write-back jobs: `WB_52` queues a buffer, `WB_53` takes a finished one
(waits up to a second, `-ENOENT`), `WB_56` the vendor's constant; for
kernel users `flcd300_wb_ioctl()` takes any write-back command. Other
`'g'` numbers: `-ENOTTY`.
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
720p), `output_type` (`enum lcd300_otype`, the vendor's numbers: HDMI 1080p60 is 15 on NA51103, 14 on NA51068), `gui_bpp` (16
or 32), `fb1_pan_display`, `not_clean_screen`, `lcdc_freeze`; accepted:
`gui_ddr`.

## /proc/flcd300/pip

Mode, outputs, each plane's state and memory, the entity's counters.

## Differences from the vendor module

- The planes' memory without the HDAL (`suspend_state=0`) comes from
  `dma_alloc_coherent()`: with no CMA area a 1080p 16-bit GUI (4 MiB) does not
  fit in one allocation (the default desktop is 720p).
- No RLE, palette, frame-rate conversion, twin monitor, LCD310 #1
  (`flcd300_1` has no pip), IQ registers.
- Tested in qemu-bench (`tests/flcd300_selftest`, `tools/flcd300`): modes,
  colour bars on the GUI plane scaled to the desktop, a 4:2:0 frame through em
  on plane 0, the ioctls; the frame read back through the write-back
  (pixel checks of the HD picture, 2x up and 1/2 down). `tests/wb_selftest`:
  one buffer (4:2:2 with a margin, 4:2:0) and the ring mirrored on LCD210,
  pixel checks and a CVBS screendump (`cvbswb`). On the host
  (`tests/flcd300_vg_test.c`): lcd0vg's frames (`vg_queue.h`: queue, frame
  ends, stops, a stop while a frame end sets plane 0 up) and a three-thread
  stress run in the driver's locking.
