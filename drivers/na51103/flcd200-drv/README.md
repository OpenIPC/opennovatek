# open_flcd200-drv (vendor `hdal/kdrv_videoout/lcd210/flcd200-drv.ko`)

The LCD210 controller (`lcd2@f0820000`, `"nvt,lcd200"`): binds the tree
node, maps the registers, sets the pixel clock (named after the node's
address: `f0820000.lcd2`, `2f0820000.lcd2` in AArch64) and takes
the frame-done interrupt. Its API (`lcd200_hw_*`,
`include/videoout/lcd200_hw.h`) is used only by open_flcd200-pip: mode
(BT.656 NTSC/PAL or RGB 1024x768 .. 1920x1080 to the VGA DAC), plane
addresses and formats, PIP windows, blending, priorities, colour key,
palette, colour management. A timer stands in for the interrupt when it
does not come (controller off, no clock, emulation), so video jobs always
finish. Registers and the mode sequence:
[docs/videoout-lcd210-tve.md](../docs/videoout-lcd210-tve.md).

`/proc/flcd200/register` (dump), `/proc/flcd200/pattern_gen` (0/1).

Parameters: `show_l2_reg_write` (log every register write), `single_vout`
(accepted).

The vendor's `kdrv_vout_lcd200_set/get` (about 30 numbered operations),
`dev200_construct`, `lcd200_init`... are replaced by the `lcd200_hw_*`
calls; nothing outside the LCD210 modules used them. NA51103's LCD210 has
no scaler: as the vendor, a desk size different from the output is refused.
Colour management (`0x400..0x40c`) is written as the vendor's words
(`lcd200_cm0..3()`, `lcd200_logic.h`): its defaults at each mode, the
IQ calls on top; `/proc/flcd200/{brightness,saturation,hue,sharpness,contrast}`
are the vendor's files (its texts and ranges). The vendor's gamma tables
go in with each RGB / VGA mode. The hardware cursor (`lcd200_hw_cursor_*`,
open_flcd200-pip's `LCD200_IOC_SET_IOCURSOR`): 32x32 at 2 bits a pixel,
its place rewritten at each frame interrupt while it is on, as the
vendor's handler does. Not implemented: the CVBS screen position/size
/proc files (`cvbs_screen_pos`, `cvbs_screen_sz`), `mouse_posscale`,
`fill_pattern`, `dac_inputsel`.
