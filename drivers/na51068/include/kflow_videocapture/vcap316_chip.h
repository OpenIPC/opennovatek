/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 (NT98321/NT98323, vcap316_common.ko 0.2.12) for the shared
 * vcap316 driver: this header wins over drivers/na51103's of the same
 * name (chip.mk puts include/ first). docs/vcap316-68.md has the evidence
 * for every value.
 */
#ifndef _KFLOW_VIDEOCAPTURE_VCAP316_CHIP_H_
#define _KFLOW_VIDEOCAPTURE_VCAP316_CHIP_H_

/* versions: module 0.2.12; VER and vcap_kdrv_get_version() 0x202, ioctl structures 0x203 */
#define VCAP_VERSION_STR		"0.2.12"
#define VCAP_KDRV_VERSION_STR		"0.2.2"
#define VCAP_IOC_VERSION_STR		"0.2.3"
#define VCAP_KDRV_VERSION		0x000202
/*
 * The input-device API keeps the NA51103 struct vcap_input_dev_t (the
 * SDK's 0x202 layout differs, and no NA51068 module uses the API), so it
 * keeps NA51103's version too.
 */
#define VCAP_INPUT_VERSION		0x000301
#define VCAP_IOC_VERSION		0x000203
/*
 * vcap316_common 0.2.11 (the AHB88N04R-LM's build, host0 0.2.3) checks its
 * ioctl structures for 0x202 where 0.2.12 checks 0x203; its 33 command
 * words (_IOC sizes) are 0.2.12's, and the LM's HDAL (Aug 2021) fills
 * 0x202. Both are served.
 */
#define VCAP_IOC_VERSION_OLD		0x000202
#define VCAP_CHIP_DESC			"NA51068"

/*
 * Per-channel block: 0x280 a channel; 16 mask windows (0x28..0xA7) move
 * the source crop, scaler, MD, target crop, DMA, MD DMA and border blocks
 * up by 0x40; LL_CUR/LL_NEXT at 0x260/0x268.
 */
#define VCAP_CH_STRIDE			0x280
#define VCAP_CH_HI			0x040
#define VCAP_CH_LL			0x260
#define VCAP_MAP_SIZE			0x18000	/* the DT window; LLI SRAM from 0x10000 */
#define VCAP_FLAG_6718_SET		0
#define VCAP_INMUX_6200			0	/* the VI input mux is 0x6478/0x647C (vcap_plat.c) */
#define VCAP_PLAT_CLKS			6

/* /dev/vcap0 ABI (the NT9832x SDK's vcap_ioctl.h 0.2.3) */
#define VCAP_IOC_HOST_INIT		0x40b05602
#define VCAP_IOC_HOST_VI_MAX		16
#define VCAP_IOC_MASK_WIN_MAX		16
#define VCAP_IOC_HAS_MISC		0
#define VCAP_IOC_HAS_CSI		0
#define VCAP_IOC_PATGEN_NORM_LAST	5	/* 640x480P25 .. 1920x1080P30 */
#define VCAP_IOC_PATGEN_MODE_LAST	1	/* fixed, LFSR */
/*
 * MD_*_PARAM ids: no OUTPUT_MODE (NA51103's 4), so the level parameters
 * are one lower: 0..3 as NA51103, 4..16 are NA51103's 5..17.
 */
#define VCAP_IOC_MD_PID_IN(p)		((p) < 4 ? (p) : (p) < 17 ? (p) + 1 : 0xff)
#define VCAP_IOC_MD_PID_OUT(p)		((p) < 4 ? (p) : (p) - 1)

#endif /* _KFLOW_VIDEOCAPTURE_VCAP316_CHIP_H_ */
