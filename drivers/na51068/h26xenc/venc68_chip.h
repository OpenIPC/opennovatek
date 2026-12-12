/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068's H.26x encoder (vendor hdal/kdrv_videoenc/h26xenc.ko 0.2.76,
 * "nvt,h26xenc", 0xFC600000, SPI 7) against NA51103's, from which the
 * open driver's sources come (../../na51103/kdrv_venc, see
 * docs/h26x-enc68.md).  Included by venc_reg.h through VENC_CHIP_HDR.
 */
#ifndef _VENC68_CHIP_H_
#define _VENC68_CHIP_H_

/* the codec's registers sit 0x3000 into the window, a wrapper at 0 */
#define VENC_REG_OFS		0x3000
#define VENC68_WRP_CODEC_EN	0x000
#define VENC68_WRP_1_CFG	0x014
#define VENC68_WRP_1_CACHE	0x020

/* h26x_open's interrupt enables, every picture's (no frame time-out) */
#define INT_EN_OPEN		0x13101301u
#define INT_EN_JOB		0x10101301u
/*
 * so the picture's time-out (0x09C) stays 0 as it was: NA51103's value
 * (venc_prepare) is untried on this chip, whose interrupt is off anyway
 */
#define VENC_NO_FRAME_TO	1

/* the register image, H26XRegSet: 0x020..0x1224 (h26x_getHwRegSize 0x1208) */
#define VENC_IMG_END		0x1228
#define VENC_REPORT_WORDS	87	/* the link list's dump, 0xD14.. */

/* h26xEnc_wrapLLCmd's parts of the image */
#define VENC_LL_PARTS \
	{ 0x020, 146 }, { 0x400, 81 }, { 0x550, 32 }, { 0x600, 252 }, \
	{ 0x9F0, 57 }, { 0x1000, 138 }

#define VENC_H264_FUNC0_B26	0	/* h264Enc_wrapSeqCfg leaves it 0 */
#define VENC_PIC_FIRST		0	/* no "first pictures" bit */
#define VENC_H264_WIDE_MAX	2175	/* width < 0x880 */
/* h264/h265Enc_queryPaMemSize: NA51068's sizes (venc_ref_size) */
#define VENC_REF_SIZE_NA51068	1
/* TMNR: NA51068's own layout, buffers and defaults (venc68_tmnr.c) */
#define VENC_TMNR_IMPL		"../h26xenc/venc68_tmnr.c"
#define VENC_TMNR_CHIP_FIELDS \
	u32 ext;			/* the statistics buffer (0x10E8) */ \
	u16 r10c4[4];			/* 0x10C4 / 0x10C8, 12 bits each */ \
	u16 ycc68_a[16][3];		/* reference compression, 0x10FC.. */ \
	u16 ycc68_b[16][3];		/* 0x119C.. */ \
	u16 ycc68_c[8][2];		/* 0x117C.. */

#define VENC_OF_COMPAT		"nvt,h26xenc"
#define VENC_PROC_DIR		"kdrv_h26xe"
#define VENC_DRV_NAME		"h26xenc"
#define VENC_MOD_NAME		"open_h26xenc"
#define VENC_PROC_TITLE		"open_h26xenc: NA51068 H.264/H.265 encoder"
#define VENC_MOD_DESC		"NA51068 H.264/H.265 encoder (open replacement for h26xenc)"

#ifdef __KERNEL__
struct venc_engine;
void venc68_wrapper_init(void __iomem *base);
void venc68_clocks_get(struct venc_engine *e, char *name);
void venc68_clocks_put(void);
#define VENC_CHIP_INIT(base)		venc68_wrapper_init(base)
#define VENC_CHIP_CLOCKS(e, name)	venc68_clocks_get(e, name)
#define VENC_CHIP_CLOCKS_PUT()		venc68_clocks_put()
#endif

#endif
