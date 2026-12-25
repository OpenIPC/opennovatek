# open_lcd_codec (vendor `hdal/kdrv_videoout/lcd_codec/lcd_codec.ko`)

The registry that joins the display controllers (LCD310: `open_flcd300-pip`,
LCD210: `open_flcd200-pip`) with the encoders behind them (`open_nvt_hdmi20`,
`open_nvt_tve100`). API and structures: [`include/videoout/lcd_codec.h`](../include/videoout/lcd_codec.h);
codec ids: [docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md#lcd_codec).

Load first of the display modules (`Load_NT98331`: before `nvt_tve100.ko`); no
parameters.

## Exported symbols

The vendor's 10: `codec_driver_register`, `codec_driver_deregister`,
`codec_pip_new_device`, `codec_pip_remove_device`, `codec_get_output_type`,
`codec_get_rootproc`, `codec_middleware_init`, `codec_middle_exit`,
`codec_proc_init`, `codec_proc_remove`.

- An encoder registers one `codec_driver_t` per output type (codec id = the
  vendor's `output_type_t` number); `probe(private)` runs at registration.
- A display registers a `codec_setup_t` per output it feeds, naming the codec
  in `device.output_type`, with a `videoout_dev_info_t` as `tunnel_data`.
- When both are there (in either order) `enc_proc_init()` and
  `setting(tunnel_data)` run; calling `codec_pip_new_device()` again with the
  same setup re-runs `setting()`; with another output type the display moves
  over (`enc_proc_remove()` on the old one). `codec_pip_remove_device()` and
  `codec_driver_deregister()` undo it; a display's request survives its
  encoder being unloaded and reloaded.

`videoout_dev_info_t` has the vendor's six fields and, after them, the exact
timing (width, height, fps, CEA VIC, picture aspect), which the HDMI encoder
needs for modes the vendor's resolution enum does not list.

Differences from the vendor module: one display may hold several codecs at
once (LCD310 drives HDMI and VGA together; the vendor allowed one per display
and drove the VGA DAC behind the registry's back); a codec is refused only if
another display uses it.

## /proc/flcd_codec

| File | |
|---|---|
| `codec_reg_info` | every codec id: its encoder (or none yet) and the display using it |

The encoders add their own entries here (`hdmi20`).
