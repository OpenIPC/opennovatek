# open_h26xenc (vendor `hdal/kdrv_videoenc/h26xenc.ko` 0.2.76)

Driver for NA51068's H.264 / H.265 encoder (`h26xenc@fc600000`,
`"nvt,h26xenc"`, SPI 7). The engine is NA51103's generation behind a
wrapper ([../docs/h26x-enc68.md](../docs/h26x-enc68.md)), so this module
is NA51103's open_kdrv_venc ([../../na51103/kdrv_venc/](../../na51103/kdrv_venc/README.md))
compiled through one-line wrappers, with [`venc68_chip.h`](venc68_chip.h)
setting what differs (through `VENC_CHIP_HDR`, see
`../../na51103/kdrv_venc/venc_reg.h`) and [`venc68.c`](venc68.c) adding
the wrapper set-up, the three clocks and NA51068's module parameter.

    insmod open_h26xenc.ko h26x_enc_max_width=3840 h26x_enc_max_height=2160 \
        h26x_enc_max_chn=36 max_total_cam_ch=36       # vg_boot.sh

## What differs from open_kdrv_venc

- The codec registers at `+0x3000` of the window; the wrapper at `+0`
  gets `h26x_initWrap`'s three words at probe.
- Clocks `venc_aclk` (gated per picture with
  `h26x_enc_auto_gating_clock`), `venc_mclk`, `venc_pclk` (on while bound).
- The link list's parts of the register image, an 87-word report, the
  image to 0x1227, INT_EN 0x13101101 at open and 0x10101301 in each
  picture, no FUNC_CFG0 bit 26 (H.264), no PIC_CFG bit 9, H.264's wide
  search range to width 2175 (docs).
- TMNR in NA51068's layout ([`venc68_tmnr.c`](venc68_tmnr.c): another
  register map past 0x10C4, a statistics buffer, other tables, sizes and
  defaults), checked against the vendor driver run in qemu (docs).
- `/proc/kdrv_h26xe` (the vendor's name), platform driver `h26xenc`.
- Module parameters: the vendor's `h26x_enc_max_width/height`,
  `h26x_enc_max_chip`, `h26x_enc_max_chn`, `h26x_enc_link_list`,
  `max_total_cam_ch`, `h26xenc_max_ll_num`, `h26x_enc_auto_gating_clock`,
  `h26x_enc_auto_sleep_sram`, `h26x_enc_disable_rotation` (accepted;
  rotation stays available); NA51103's `h26x_enc_set_info_pool` and
  `h26xe_clk` are there too (`h26xe_clk` sets the `venc_aclk` rate).

Everything else -- the kdrv API and its structures, channels, pictures,
parameter sets and slice headers, SVC / long-term references, rate
control hooks (`rc_cb_init`), OSG and masks, AQ, row RC, ROI, QP map,
slices, GDR, rotation, `/proc` contents -- is NA51103's open_kdrv_venc
(see its README for what it does and does not do).

## Exports

`kdrv_videoenc_open/close/set/get/trigger`, `rc_cb_init` (the vendor's),
`rc_cb_release`, `rc_cb_get_state`.

## Tests

- `tests/h26xenc_test.c` (host): the link list (length 717, every command
  word at the vendor's index, the dump and end words), the image's extent,
  the interrupt enables, FUNC_CFG0 / PIC_CFG bits and H.264's search range
  in H.264 and H.265 pictures; TMNR's buffer sizes and placement, every
  register of its block with the defaults, the first-frame bits and the
  seeds. The shared logic is
  `../../na51103/tests/kdrv_venc_test.c`'s (`make -C ../na51103 test`).
- `tests/venc_selftest/` (target): NA51103's venc_selftest with
  NA51068's TMNR defaults (H.264 / H.265 with driver and caller memory, SVC
  and long-term references, TMNR, rotation; 110 checks), in qemu-bench's nt98323 and nt98321
  (`venc` model at the codec's address), with and without open_nvt_vencrc;
  `tests/venc_e2e/` the encode path through usr_proc, em and
  open_kflow_videoenc (57 checks). With x264 / x265 in the qemu build the
  model codes the slices under the driver's headers: both log their
  pictures (`dump_bs`), and `qemu-boot.sh` decodes them with ffmpeg
  against their source (`../../na51103/tests/venc_psnr.py`; 41..52 dB
  luma). Without them the slice data is filler and that check is
  skipped. Temporal layers / long-term references (venc_selftest's
  run_svc, a moving source) and H.265 in slices of whole CTB rows (intra)
  are coded for real too (the model rebuilds an encoder at the reference the
  driver names); report statistics are the model's; nothing has run on
  hardware.
