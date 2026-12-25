# open_flcd200-pip (vendor `hdal/kflow_videoout/lcd210/flcd200-pip.ko`, NA51068)

LCD210 (`lcd200@fdb00000`, `"nvt,lcd200"`, SPI 12, clock
`fdb00000.lcd210`): CVBS through the TV encoder and VGA. NA51068's
vendor stack has no `flcd200-drv.ko`: the controller code is in
`flcd200-pip.ko` (2.0.34). This module is NA51103's
[open_flcd200-drv](../../na51103/flcd200-drv/) and
[open_flcd200-pip](../../na51103/flcd200-pip/) in one object, started in
that order.

    insmod flcd200-pip.ko suspend_state=1

`/dev/hdal_lcd200_0` numbers and the 168-byte `struct lcd200_mp` are the
vendor's (`tests/videoout68_test.c`); `/dev/fb3..fb5`; em entity
`lcd200vg`. Parameters: the vendor's 15; `bootlogo_state` (not in
NA51103's AArch32 module; its AArch64 2.0.39 has it too) is accepted.

The App also names `/dev/hdal_lcd200_1`; NA51068 has one LCD210 and the
vendor module registers no second device either.

Plane memory comes from kwrap's `vos_mem_alloc_contiguous()`, which on
these boards (no CMA area) falls back to the DMA allocator
(`include/linux/soc/nvt/fmem.h`).

Tested in qemu-bench (`nvt-lcd210` and `nvt-tve100`: LCD210's picture
is the `lcd210` console, its frame interrupt is modelled): load with
`suspend_state=1`, `flcd200 init 0` (CVBS NTSC), `flcd200 bars` (ARGB1555
bars on plane 1, `/dev/fb1` here), `flcd200_selftest` (0 failures; its
YUV422 bars on plane 0 under them), whose "=== shot cvbs" screendump
`tests/qemu-boot.sh` checks pixel by pixel; unload.
