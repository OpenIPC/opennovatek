# open_flcd300-drv (vendor `hdal/kdrv_videoout/lcd310/flcd300-drv.ko`)

The LCD310 controllers (`lcd3@f0800000` `"nvt,lcd300"`, `lcd3@f0810000`
`"nvt,lcd300_1"`): registers, clock, frame-end interrupt. Registers and
sequences: [docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md).
Load after `open_flcd300-common.ko`.

Interface (to `open_flcd300-pip`, [`include/videoout/lcd310.h`](../include/videoout/lcd310.h)):
`lcd310_get`, `lcd310_set_mode` (pixel clock, timing, desktop and output
scaler), `lcd310_stop`, `lcd310_set_plane` / `lcd310_flip` (taken at the next
frame; a `lcd310_set_plane` that only moves the buffer writes the two
addresses, as the vendor does per frame, not the plane's scaler, CSC and
colour blocks again; on NA51103 each plane change shares the line FIFO
among the planes shown again, as the vendor, a window past the desktop
taking no share, and a mode change writes that split before the timing
generator starts: with the GUI plane's window left empty an NT98332 at
1920x1080 wrote nothing back), `lcd310_set_mixer`, `lcd310_set_blend`, `lcd310_set_ckey`,
`lcd310_set_vsync_cb` (called from the IRQ thread at each frame end),
`lcd310_frame_count`, `lcd310_get_info`.

Probing touches nothing but the interrupt enable, the palette's first
entries and the high-priority DDR requests (`ddr_req`): an output U-Boot started
(the boot logo) stays up until a mode is set, and stays when the module is
unloaded.

## /proc/flcd300 (and /proc/flcd300_1)

| File | |
|---|---|
| `lcdc_state` | running or not, frames and interrupts counted, the mode, each plane |
| `ddr_req` | the high-priority DDR requests, the vendor's file: `echo <enable 0/1> <plane 0~2> <y_hth> <y_lth> <cbr_hth> <cbr_lth> > ddr_req` (levels 0..1023, each high at least its low; numbers left out stay), read: the levels and the request counters. On at 128 / 32 from probe, as the vendor |
| `brightness`, `contrast`, `hue`, `hue_sat`, `sharpness`, `ce`, `ygamma` | the vendor's IQ files, its formats: planes 0 and 1's colour blocks, `echo <plane> <values> > file` written at once (see below) |

## Colour blocks and the hardware cursor

Planes 0 (video) and 1 (GUI) each have YUV adjust (`0x300` + 0x14n:
brightness, contrast and its mode, hue and saturation of six colour
sectors), a Y gamma curve (`0x340` + 0x14n, `0x380` + 0x40n, `0x368`
bit n), contrast enhancement (`0x204` + 0x18n, its block sizes from the
plane's size) and sharpness (`0x6C8` + 0x18n, `0x6C4` bit n, the shared
filter tables at `0x600..0x6C0`), with the vendor's defaults written at
each mode: adjustments off, its gamma curve on, contrast enhancement on
at 20, sharpness off; the cursor's 15 colours; plane 1's Y offset 0x100
less `dark_level` (64, as the vendor). `lcd310_get_iq()` /
`lcd310_set_iq()` (`struct l3_iq`, `lcd310_logic.h`) for the pip and
kernel users; `lcd310_cursor_pos/enable/colors/image()` for the hardware
cursor (64x64, 4 bits a pixel, `0x700`, `0x704..0x73C`, `0xE000`).
Registers: [docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md#colour-blocks-and-the-hardware-cursor).

## Parameters

`show_ld_reg_write` (log every register write), `dark_level` (plane 1's
Y offset, 64); accepted and ignored: `single_vout`, `regv_test`.

## Differences from the vendor module

The vendor queued register changes as events for a tasklet and wrote them from
the frame interrupt; here a change is written at once under the controller's
lock and the update bit makes the controller take the whole set at the next
frame. Its exports (`dev_*`, `kdrv_vout_lcd310_*`) had no users outside the
LCD310 modules.
