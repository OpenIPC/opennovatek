# open_h26xdec (NA51068)

Replaces `hdal/kdrv_videodec/h26xdec.ko` (0x00102b00 on AHB80N16T-LM-V2
and NBD80N32RA-KL, 0x00102b02 on AHB80N04R-MH, 0x00102300 on
AHB88N04R-LM): the H.264 / H.265 decoder driver behind
`open_kflow_videodec`.

The driver is NA51103's (one-line wrappers of `../../na51103/h26xdec/`, see
[its README](../../na51103/h26xdec/README.md)): parsers, DPB, output
order, B-frames, H.265 Main, wrapped bitstreams. The block is the same IP;
what NA51068 programs differently ([docs/h26xdec.md](../docs/h26xdec.md))
comes in through:

- [`include/kdrv_videodec/h26xd_chip.h`](../include/kdrv_videodec/h26xd_chip.h):
  clock names, list reset without polling, no `0x302c`, the H.264
  interrupt from the core's flags, NA51068's init (wrap resets,
  `0x20222`, `0x1808 = 0x11f`, gating bits), the H.265 FIFO flow, tile
  limits, `dbglevel` as the level's `/proc` name. NA51103's header of the
  same name has its values; the shared sources read only these macros.
- [`h26xd_hw68.c`](h26xd_hw68.c): the H.264 list in the vendor's order
  and values and NA51068's reduced copy (ratios 2, 4, 8, 16).
- [`h265_hw68.c`](h265_hw68.c): the H.265 list (AD and BIN together
  without tiles, in sequence with them), NA51068's image words, the
  reduced copy.
- [`h26xd_main.c`](h26xd_main.c): the parameter names of the NA51068
  build: `dbglevel`, `dbgpos`, `dbg_mode` (NA51103's `h26xd_*`),
  `h264d_ignore_dec_err_flag`, `h26xd_ignore_ad_err_flag`,
  `h26xd_sw_gate` (accepted, not used). NA51103's names are accepted too.

H.265 needs no CABAC buffer from user space unless a picture has tiles:
the AD -> BIN command area and the work areas are a coherent buffer the
driver takes at probe, sized for `h26xd_max_width` x `h26xd_max_height`
(about 290 KiB for 3840x2160). Without it H.265 pictures fail and H.264
still decodes.

Load (`vg_boot.sh`, AHB80N16T-LM-V2):

    insmod open_h26xdec.ko h26xd_max_width=3840 h26xd_max_height=2160 max_total_cam_ch=32 h265_max_support_vps=2 h265_max_support_sps=2

## Interface

The vendor's four exports (`kdrv_videodec_h26x_open/close/set/trigger`)
plus NA51103's `kdrv_videodec_h26x_get` (chip info, H.265 CABAC size),
which open_kflow_videodec uses. The parameter block between the two is
NA51103's (`include/kdrv_videodec/kdrv_videodec.h`), not the SDK's 0x64
one: both ends are open modules; vendor kflow_videodec with open_h26xdec
(or the reverse) is not supported.

`/proc/videograph/h26xd/`: `param`, `mod_param`, `counter`,
`utilization`, `job`, `dbglevel`. The vendor's `dbg_mode`, `dbgpos`,
`joblog`, `local_buf_param`, `wakeup` are not provided.

## Tests

- `tests/h26xdec68_test.c` (`make test`): the chip constants, the H.264
  list command by command against the vendor's, the reduced copy's word
  and layout for the four ratios. The shared code: NA51103's
  `h26xdec_test`.
- `tests/h26xdec_selftest/` (NA51103's, built here) and
  `tests/h26xdec68_selftest/` (`make selftest`) in qemu-bench's
  `nt98323` / `nt98321` (`nvt-h26xdec`, `na51068=on`): H.264 IDR + 5 P,
  a wrapped bitstream, H.264 with B-frames in display order, x265 IDR +
  5 P and a B-pyramid, every picture equal to ffmpeg's; the reduced copy
  for each ratio and codec (H.265 without a CABAC buffer).
- `tests/vdec68_e2e/`: the same streams through usr_proc, em and
  open_kflow_videodec.

Not verified on hardware: the parameter words, the H.265 work areas'
contents and sizes, the in-list resets (see the doc's last section).

## Differences from the vendor module

NA51103's list applies (synchronous single engine, display-order
callbacks, no concealment before the first IDR), and: the optional DT
clock-rate properties of the AHB80N04R-MH build are not read; the debug
`/proc` files above are missing.
