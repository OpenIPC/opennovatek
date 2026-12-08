# open_flcd200-pip (vendor `hdal/kflow_videoout/lcd210/flcd200-pip.ko`)

What the LCD210 shows and its interfaces. Load after open_em,
open_lcd_codec, open_nvt_tve100, open_flcd200-common and open_flcd200-drv;
the boards' line is `insmod flcd200-pip.ko gui_ddr=0 suspend_state=1`.
ABI header: [`include/videoout/lcd200.h`](../include/videoout/lcd200.h).
In AArch64 the layouts are the vendor's AArch64 build's (2.0.39, NBD80N36RA-KL-V3):
its physical addresses are `unsigned long`, so `struct lcd200_mp` is 184
bytes (SET_MP_INIT `0x40b86823`), `struct lcd200_wbaddr_ex` 96
(`0x40606833`), and GET_FBPADDR copies 8 bytes under its 4-byte number.
32-bit callers of the AArch64 kernel (CONFIG_COMPAT) get the AArch32 layouts:
`/dev/hdal_lcd200_0` converts `struct lcd200_mp` (168 bytes) for SET_MP_INIT
and GET_MP; the framebuffers (open_flcd200-common's `fb_compat_ioctl`, under
the fb lock as the native path) convert SET_WBADDR_EX (64 bytes) and the
72-byte `struct fb_cursor` of SET_IOCURSOR and copy 4 bytes for GET_FBPADDR;
the rest is passed on.

## Framebuffers

Three, one a plane, in plane order (`fix.id` `flcd`, `flcd1`, `flcd2`);
as the vendor's, registered at load only with `suspend_state=0`, else by
the HDAL's SET_MP_INIT and gone again with SET_MP_UNINIT (libhdal refuses
`HD_VIDEOOUT_PARAM_DEV_CONFIG` while `/dev/fb3` exists). The App sets
LCD310 up first, so they come after the LCD310's. Default formats YUV422 (plane 0, also the video
plane), ARGB1555, ARGB1555; `fb_max_wh` (720x576) sized buffers until the
HDAL's SET_MP_INIT gives sizes and, optionally, its own buffers
(`buf_paddr`). `fbN_num` buffers each for y panning (`fb1_pan_display` for
plane 1); `fb0_fb1_share` shares plane 0's memory.

Ioctls on them (magic `'h'`, the vendor's 21): GET/SET_EDID, GET_FBPADDR,
GET/SET_INDIM_OTYPE, SET_COLOR_KEY, GET/SET_INFMT, GET/SET_PLANE_STATE,
GET/SET_LAYER_MAPPING, GET/SET_BLENDING, SET_PALETTE, GET_INFO,
SET_DISPDEV, SET_CHIPSTATE, GET/SET_IQ, the 2.0.39 pair the 64-bit App
calls -- SET_WB_XY_OFT (`0x401c6834`, 7 ints: kept, not applied; the
vendor uses them only while `cvbs_start_oft_en` is set) and
GET_WB_XY_OFT_EN (`0x80046835`, that parameter) --, SET_BOOTLOGO_STATE
(`0x40046832`, 2.0.39's: sets `bootlogo_state`),
SET_WBADDR_EX: plane 0 shows
LCD310's write-back ring (the vendor's `d1wb` mirror, HD on CVBS): at each
frame, once both halves of the shared memory carry the magic, buffer
(LCD310's write index - `wb_guard_buf`), 4:2:2, over any video frame; the
ring takes 2..5 buffers (open_flcd300-pip's side 3..5, as the vendor's).
`flcd200_set_wbaddr_ex()` does the same for kernel users
(`videoout/lcd200_hw.h`). See
[docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md#write-back).

## /dev/hdal_lcd200_0

| Command | |
|---|---|
| `0x40a86823` SET_MP_INIT (AArch64 `0x40b86823`) | `struct lcd200_mp` (168 / 184 bytes): desk, output, planes; starts the display, registers the em entity unless `homology` |
| `0x40046824` SET_MP_UNINIT | stops it |
| `0x80046825` GET_MP_INIT_DONE | int |
| `0x80046826` GET_MP | the whole `struct lcd200_mp` (int-sized command, as the vendor's) |

Others return 0, as the vendor's.

## em entity

`lcd200vg`, TYPE_DISPLAY2 (0x62), 1 chip, 1 engine, 1 minor. `putjob`
queues the frame (`in_buf.buf[0].addr_pa`, up to 16); at each frame done
the newest goes to plane 0, frames it overtook and the one it replaces
finish (JOB_STATUS_FINISH). `stop` finishes everything held and puts plane
0's framebuffer back. `register_clock` takes gs's reference clock; each
frame end schedules a tasklet that reports the time to it
(`video_process_tick`), out of the hard interrupt, since gs then puts the
display's window jobs (`statistic`: `clock on|off, frame ends reported`).

## Outputs

`lcd200_drv_otype_t` 0..6: CVBS NTSC / PAL (to the TV encoder) and VGA
1024x768, 1280x720, 1280x1024, 1600x1200, 1920x1080 (to the VGA DAC);
HDMI otypes are refused (HDMI is the LCD310's). The mode goes to the
encoder through open_lcd_codec (lcdc LCDC_210, codec = output_type_t).

## /proc/flcd200

`output_type`, `input_res`, `pip_mode`, `blend` (read, write to set),
`statistic` (frames, jobs in / done / dropped).

## Parameters

All of the vendor's: `suspend_state` (0: start at load from `desk_res`
and `output_type`, here lcd200_drv_indim_t / otype values; 1: wait for
SET_MP_INIT), `gui_ddr`, `fb0_num`..`fb2_num`, `fb_max_wh`,
`fb0_fb1_share`, `fb1_pan_display`, `d1wb` (no em entity), `vs_width`,
`vs_height` (accepted), `wb_guard_buf` (the write-back ring's distance);
the AArch64 vendor's 2.0.39 adds `cvbs_start_oft_en` (kept: GET_WB_XY_OFT_EN
returns it, the offset is not applied) and `bootlogo_state` (accepted).

## Differences and gaps

- Frames are not checked against the desk size (no scaler); YUV420 input
  is not supported by the controller.
- `LCD200_IOC_SET_IOCURSOR` (the vendor's dev_cursor(); the argument is a
  pointer to the kernel's `struct fb_cursor`, `struct lcd200_fb_cursor`:
  72 bytes in AArch32, 104 in AArch64, as the vendor's copies it; as the
  SDK's `test_lcd_cur` sends it): wider or taller than 32 `-ENXIO`; a
  new image / shape / colour map hides it first; colours from the map's
  entries 1..3 (the vendor also wrote entry 0, over the place register:
  not kept); a 32-line 2-bit image; `FB_CUR_SETPOS` places it; `enable`.
- Not implemented: the virtual screen, per-plane windows /proc, the
  vendor's panic/printout notifiers.
