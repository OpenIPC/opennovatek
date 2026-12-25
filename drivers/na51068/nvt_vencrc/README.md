# open_nvt_vencrc (vendor `hdal/nvt_vencrc/nvt_vencrc.ko` 0.1.51)

The H.26x rate control, plugged into open_h26xenc through `rc_cb_init()`.
NA51068's vendor module is an older build of the same code as NA51103's
(0.1.56): the same callback table, the same `/proc/vencrc` files (`info`,
`loglevel`, `cmd`), no module parameters. This module is NA51103's
open_nvt_vencrc ([../../na51103/nvt_vencrc/](../../na51103/nvt_vencrc/README.md))
compiled through one-line wrappers, unchanged.

    insmod open_nvt_vencrc.ko        # after open_h26xenc

The structures between the encoder and the rate control
(`include/nvt_vencrc/h26xenc_rc.h`) are NA51103's: its `H26XEncRCParam`
has `uiCodecType` after `uiEncId` and more words at the end than NA51068's
SDK header. Both sides are open modules, so they agree; mixing it with the
vendor's h26xenc.ko (or the vendor's nvt_vencrc.ko with open_h26xenc) is
not supported.

Tests: NA51103's `nvt_vencrc_test` (host); in qemu, venc_selftest runs a
second time with it loaded (`qemu-smoke.sh`).
