# open_kflow_videoenc (vendor `hdal/kflow_videoenc/kflow_videoenc.ko` 0x01001200)

The HDAL encode flow: em's entities `h26xenc` (`TYPE_H26X_ENC`) over
open_h26xenc and `mje` (`TYPE_JPEG_ENC`) over open_kdrv_jpg, and
`/dev/videoenc`. NA51068's vendor module is an older build of NA51103's
(0x01001900) with the same entities, the same ioctl numbers and sizes
(checked in the binary: `KFLOW_VIDEOENC_HW_SPEC_INFO` is 0xCC bytes here,
which is the layout of the open header), the same `/proc/videograph/kflow_videoenc`
files (NA51103's `draw_win` is extra here). This module is NA51103's open_kflow_videoenc
([../../na51103/kflow_videoenc/](../../na51103/kflow_videoenc/README.md))
compiled through one-line wrappers, built with `-DVENC_JPEG_NO_RC`:

- The JPEG side speaks NA51068's kdrv_jpg API
  (`include/kdrv_videojpeg/kdrv_videoenc_jpeg.h`: the 80-byte
  `KDRV_VDOJPGE_PARAM`, `VDOJPGE_SET_JPEG_CB_FUN` 2 and
  `VDOJPGE_SET_JPEG_PARAM` 3, a three-word result). NA51068's kdrv_jpg has
  no JPEG rate control and the vendor's flow sends none: the rate-control
  properties are parsed but not sent.
- The H.26x side is unchanged (open_h26xenc takes NA51103's kdrv
  structures).
- NA51103's `kflow_venc_dbg_bs` parameter is there; NA51068's vendor
  module has none.

    insmod open_kflow_videoenc.ko    # after open_kdrv_jpg, open_h26xenc, open_nvt_vencrc

open_kdrv_jpg's callback is global: load this after any kdrv-level JPEG
user (jpg68_selftest) is gone. Em's JPEG type is registered here, so
em_selftest (whose test entity takes type 0x33) must not be loaded.

Tests: NA51103's `kflow_videoenc_test` (host); `tests/venc_e2e/` (target)
encodes H.264, H.265 and JPEG pictures through usr_proc's trigger API, em
and this module: 57 checks, passing in qemu-bench's nt98323 and nt98321.
