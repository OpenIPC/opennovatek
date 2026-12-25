# open_flcd300-pip (vendor `hdal/kflow_videoout/lcd310/flcd300-pip.ko`, NA51068)

LCD310 as user space sees it: `/dev/hdal_lcd300_0`, `/dev/fb0..fb2`
(video, GUI, cursor planes), the em display entity `lcd0vg`, the HDMI and
VGA outputs through lcd_codec. NA51103's
[open_flcd300-pip](../../na51103/flcd300-pip/) plus
`flcd300_pip68.c` (parameters).

    insmod flcd300-pip.ko suspend_state=1       # vg_boot.sh: wait for the HDAL

## ABI against the vendor's 2.1.24

The numbers its handlers compare with (`tests/videoout68_test.c` checks
each): `/dev/hdal_lcd300_0` `SET_MP_INIT` 0x40D06723 (208 bytes),
`SET_MP_UNINIT`, `GET_MP`, `GET_MP_INIT_DONE`: the same as NA51103's.
`/dev/fbN`: the same `'g'` commands, except

- `SET_WRITEBACK` (22) carries the SDK's 16-byte `struct
  lcd300_write_back` (NA51103's XM build: 52 bytes): both are taken (the
  write-back as on NA51103, 4:2:2 only: NA51068's block has no format,
  CbCr or line-offset registers; 4:2:0 is refused);
- the XM write-back commands 52, 53, 56 and the pixel clock 54/55 on
  `/dev/hdal_lcd300_0` do not exist in the NA51068 module; they are
  answered as on NA51103 (the App does not send them).

Three planes (`max_planes` 3), so LCD210's planes are `/dev/fb3..fb5`, as
the App expects (`/dev/fb3`). `CONFIG_FB` is on in OpenIPC's 4.9 config.

Parameters: the vendor's 37; those NA51103 lacks (`fb0..3_rld`,
`fbN_max_wh`, `fbN_src_wh`, `fb0/1_state`, `dfb_size`, `vtc_wb`,
`rle_wratio`, `max_planes`, `fb0_fb1_share`, `cursor_cp_size`,
`dark_level`, `regv_test`) are accepted and not acted on.

## Tested (qemu-bench nt98323 / AHB80N16T-LM-V2, nt98321 / AHB80N04R-MH)

- `suspend_state=1`, then the HDAL's `SET_MP_INIT` as the App does it
  (`lcd300mp init 8 14 0x08000000 0x09000000`, NA51103's `tools/lcd300mp.c`: 1080p desktop,
  HDMI 1080p60, GUI and video memory in the media area): mode, HDMI,
  `/dev/fb1` 1920x1080 ARGB1555 with panning; colour bars on fb1 in a
  screendump; a 4:2:0 frame through em on plane 0 in a window
  (`flcd300_selftest`, 0 failures, its pixels read back through the
  write-back); `flcd300 selftest` on fb1 (the write-back ioctls'
  refusals); `tests/wb_selftest` (one buffer, the ring on LCD210, a CVBS
  screendump).
- `suspend_state=0 desk_res=5 output_type=11`: 720p with its own GUI
  memory, bars in a screendump.
- Not run on a board.

AHB88N04R-LM ships an older build (2.1.19): its handlers compare with the
same command numbers (checked), so the ABI above holds; not run there.
