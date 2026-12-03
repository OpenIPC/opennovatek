# open_flcd300-drv (vendor `hdal/kdrv_videoout/lcd310/flcd300-drv.ko`)

The LCD310 controllers (`lcd3@f0800000` `"nvt,lcd300"`, `lcd3@f0810000`
`"nvt,lcd300_1"`): registers, clock, frame-end interrupt. Registers and
sequences: [docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md).
Load after `open_flcd300-common.ko`.

Interface (to `open_flcd300-pip`, [`include/videoout/lcd310.h`](../include/videoout/lcd310.h)):
`lcd310_get`, `lcd310_set_mode` (pixel clock, timing, desktop and output
scaler), `lcd310_stop`, `lcd310_set_plane` / `lcd310_flip` (taken at the next
frame), `lcd310_set_mixer`, `lcd310_set_blend`, `lcd310_set_ckey`,
`lcd310_set_vsync_cb` (called from the IRQ thread at each frame end),
`lcd310_frame_count`, `lcd310_get_info`.

Probing touches nothing but the interrupt enable: an output U-Boot started
(the boot logo) stays up until a mode is set, and stays when the module is
unloaded.

## /proc/flcd300 (and /proc/flcd300_1)

| File | |
|---|---|
| `lcdc_state` | running or not, frames and interrupts counted, the mode, each plane |
| `brightness`, `contrast`, `hue`, `hue_sat`, `sharpness`, `ce`, `ygamma` | the IQ files App writes: read and write, the value kept as written; **not applied**: their registers were not worked out |

## Parameters

`show_ld_reg_write` (log every register write); accepted and ignored:
`single_vout`, `dark_level`, `regv_test`.

## Differences from the vendor module

The vendor queued register changes as events for a tasklet and wrote them from
the frame interrupt; here a change is written at once under the controller's
lock and the update bit makes the controller take the whole set at the next
frame. Its exports (`dev_*`, `kdrv_vout_lcd310_*`) had no users outside the
LCD310 modules.
