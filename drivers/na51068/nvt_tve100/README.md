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
here). The trims come from `EFUSE_CVBS_VGA_TRIM_DATA` as on NA51103, but
without a valid CVBS trim there (an NT98321's e-fuse reads 0x271) the
DAC gets 0xf0, the block's reset value and U-Boot's, not NA51103's 0x20:
on an AHB8008R-LME-NVT 0x20 left the composite out with sync and no
picture, 0xf0 shows it (a decoder looped back to BNC 1).

Tested: loads, registers the TV and VGA codecs, `/dev/tve100` and
`/proc/tve100` answer, unloads; in qemu-bench (`nvt-tve100`) the TV
standard it sets decides the CVBS console's size, and the smoke test's
screen check needs it right.

As the vendor module (its `vdac_setting()`), this build powers the CVBS
DAC on (0x44 [1:0] = 0) in the TV setting whenever LCD210 is the source,
whatever plug detection says (`TVE_CVBS_DAC_ON_SETTING`, defined in
`tve100.c` here); NA51103's does that only with plug detection or
`TV_DEV_SET_EN`. The power-off when the display goes is open_flcd200-drv's
(the vendor's flcd200-common `platform_pmu_clock_gate()`), not this
module's: the vendor's `vdac_remove()` is empty.
