/* SPDX-License-Identifier: GPL-2.0 */
/*
 * What differs between the chips that run the shared vcap316 driver: this
 * is NA51103's (vcap316_common.ko 0.4.3). A chip that shares the sources
 * puts its own kflow_videocapture/vcap316_chip.h earlier on the include
 * path (drivers/na51068/include/). Included by vcap_ioctl.h, so it must
 * also build on the host and in user space.
 */
#ifndef _KFLOW_VIDEOCAPTURE_VCAP316_CHIP_H_
#define _KFLOW_VIDEOCAPTURE_VCAP316_CHIP_H_

/* versions: module, kdrv API / input API, ioctl structures */
#define VCAP_VERSION_STR		"0.4.3"
#define VCAP_KDRV_VERSION_STR		"0.3.1"	/* /proc/vcap316/version, input_module/version */
#define VCAP_IOC_VERSION_STR		"0.3.1"
#define VCAP_KDRV_VERSION		0x000301
#define VCAP_INPUT_VERSION		0x000301
#define VCAP_IOC_VERSION		0x000301
#define VCAP_CHIP_DESC			"NA51103"

/*
 * Per-channel register block (docs/vcap316-hw.md 1.1): the stride, how far
 * everything from the source crop (B+0x68 here) on is moved, and where
 * the LL pointers sit.
 */
#define VCAP_CH_STRIDE			0x240
#define VCAP_CH_HI			0x000
#define VCAP_CH_LL			0x230
#define VCAP_MAP_SIZE			0x17000	/* what the driver maps of the 0x1A000 window */
#define VCAP_FLAG_6718_SET		1	/* register defaults write 0x6718 = ~0 */
#define VCAP_INMUX_6200			1	/* VI input mux at 0x6200..0x621F (vcap_plat.c) */
#define VCAP_PLAT_CLKS			5	/* clocks vcap_plat.c holds */

/* /dev/vcap0 ABI */
#define VCAP_IOC_HOST_INIT		0x41305602
#define VCAP_IOC_HOST_VI_MAX		32
#define VCAP_IOC_MASK_WIN_MAX		8
#define VCAP_IOC_HAS_MISC		1	/* MISC_GET/SET_PARAM, vcap_kdrv_*_misc_param */
#define VCAP_IOC_HAS_CSI		1	/* CSI sources, formats, CSI_VC, *_csi_ch_src */
#define VCAP_IOC_PATGEN_NORM_LAST	8
#define VCAP_IOC_PATGEN_MODE_LAST	2
/* MD_*_PARAM ids: the ABI's to NA51103's numbering (VCAP_MD_PARAM_MAX: none) and back */
#define VCAP_IOC_MD_PID_IN(p)		(p)
#define VCAP_IOC_MD_PID_OUT(p)		(p)

#endif /* _KFLOW_VIDEOCAPTURE_VCAP316_CHIP_H_ */
