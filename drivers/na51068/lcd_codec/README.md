# open_lcd_codec (vendor `hdal/kdrv_videoout/lcd_codec/lcd_codec.ko`, NA51068)

The registry joining the display controllers (LCD310, LCD210) and the
encoders (HDMI, TV encoder / VGA DAC). NA51068's module (1.00.01) exports
the same calls as NA51103's (`codec_driver_register/deregister`,
`codec_pip_new_device/remove_device`, `codec_get_output_type`,
`codec_get_rootproc`), so this is NA51103's
[open_lcd_codec](../../na51103/lcd_codec/) compiled unchanged; it also
provides NA51103's four extra calls (`codec_proc_*`, `codec_middle*`).

    insmod lcd_codec.ko            # first of the display modules

`/proc/flcd_codec/codec_reg_info` lists the codecs and their users.
