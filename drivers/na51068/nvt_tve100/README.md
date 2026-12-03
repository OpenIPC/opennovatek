# open_nvt_tve100 (vendor `hdal/kdrv_videoout/tve100/nvt_tve100.ko`, NA51068)

The TV encoder and the video DACs (`tve100@0`, `"nvt,tve100"`, 0xFAD00000,
SPI 33, clock `fad00000.tve100`): CVBS from LCD210, VGA from LCD210 or
LCD310. Same IP and interface as NA51103: NA51103's
[open_nvt_tve100](../../na51103/nvt_tve100/) through a wrapper. The vendor
module (1.00.10) has 22 of NA51103's parameters and exports
`platform_video_dac_config`, `platform_get_vga_src`,
`platform_tve100_config` (kept), `tve100_proc_init/remove` (no users, not
kept).

    insmod nvt_tve100.ko hotplug_enable=0

NA51068 difference: the e-fuse has no CVBS ability bit and the vendor
module does not ask; every package has CVBS (`TVE_CVBS_AVAILABLE()` is 1
here). The trims come from `EFUSE_CVBS_VGA_TRIM_DATA` as on NA51103.

Tested: loads, registers the TV and VGA codecs, `/dev/tve100` and
`/proc/tve100` answer, unloads (qemu-bench, where the block is an
unimplemented window: the DAC writes are not checked).
