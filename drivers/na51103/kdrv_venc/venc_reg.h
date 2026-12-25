/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103 H.264 / H.265 encoder registers (vendor kdrv_venc.ko, "nvt,venc",
 * 0xF0500000, irq 7).  Worked out from the vendor driver; the full map,
 * with what each field is and which code writes it, is in
 * docs/h26x-enc.md.  Offsets are from the register base.
 */
#ifndef _VENC_REG_H_
#define _VENC_REG_H_

/*
 * Another chip with this engine (NA51068's h26xenc) compiles these
 * sources with -DVENC_CHIP_HDR='"<its header>"', which sets the values
 * below that differ before their NA51103 defaults apply.
 */
#ifdef VENC_CHIP_HDR
#include VENC_CHIP_HDR
#endif

/* control */
#define VENC_CTRL		0x000
#define  CTRL_SWRST		(1u << 4)
#define  CTRL_START		(1u << 8)
#define  CTRL_BUSY		(1u << 12)
#define  CTRL_BURST128		(1u << 16)	/* DRAM burst 128 bytes, else 256 */
#define  CTRL_BSDMA_EN		(1u << 20)
#define  CTRL_BSOUT_EN		(1u << 24)
#define  CTRL_DMA_DIS		(1u << 27)
#define  CTRL_CHKSUM_EN		(1u << 28)
#define  CTRL_CLK_EN		(1u << 29)
#define  CTRL_PCLK_EN		(1u << 31)
#define VENC_INT		0x004		/* status, write 1 to clear */
#define  INT_FINISH		(1u << 0)
#define  INT_BSDMA		(1u << 4)
#define  INT_ERR		(1u << 8)
#define  INT_TIMEOUT		(1u << 9)
#define  INT_FRAME_TIMEOUT	(1u << 10)
#define  INT_BSOUT_FULL		(1u << 12)
#define  INT_FBC_ERR		(1u << 20)
#define  INT_SRC_DECMP_ERR	(1u << 24)
#define  INT_SRC_D2D_OV		(1u << 25)
#define  INT_SWRST		(1u << 28)
#define  INT_DMA_DIS		(1u << 30)
#define  INT_ALL		0x11101711u	/* what the vendor clears before a start */
#define VENC_SRAM_CFG		0x008		/* bit 31: load the register image */
#define  SRAM_LOAD		(1u << 31)
#define VENC_VERSION		0x00C
#define VENC_LL_ADDR		0x010		/* link list, physical */
#define VENC_LL_CFG		0x014		/* [7:0] jobs, [15:8] dummy writes, [31:16] timeout */
#define VENC_CUR_JOB		0x018		/* [15:0] job the engine is at */

/* the register image: what the driver builds a picture in, 0x020.. */
#define VENC_IMG_START		0x020
#ifndef VENC_IMG_END
#define VENC_IMG_END		0x445C		/* the vendor's direct load copies up to here */
#endif
#define VENC_IMG_WORDS		((VENC_IMG_END - VENC_IMG_START) / 4)
#define VENC_INT_EN		0x020		/* image word 0 */
#ifndef INT_EN_OPEN
#define  INT_EN_OPEN		0x12101701u	/* h26x_open: time-outs (bits 9, 10) on too */
#endif
#ifndef INT_EN_JOB
#define  INT_EN_JOB		0x10101701u	/* every picture's image */
#endif
#define VENC_SRC_Y		0x024
#define VENC_SRC_C		0x028
#define VENC_REC_Y		0x02C
#define VENC_REC_C		0x030
#define VENC_REF_Y		0x034
#define VENC_REF_C		0x038
#define VENC_SRCOUT_Y		0x03C
#define VENC_SRCOUT_C		0x040
#define VENC_COLMV_WR		0x044
#define VENC_COLMV_RD		0x048
#define VENC_SIDE_WR		0x04C
#define VENC_SIDE_RD		0x050
#define VENC_H265_AUX		0x054		/* H.265 only, one buffer a channel */
#define VENC_RRC_WR		0x05C
#define VENC_RRC_RD		0x060
#define VENC_QPMAP		0x064
#define VENC_NAL_LEN		0x068
#define VENC_BSDMA		0x06C
#define VENC_BSOUT		0x070
#define VENC_BSOUT_SIZE		0x07C
#define VENC_HDR_LEN		0x080		/* bytes in the BSDMA headers */
#define VENC_SRC_LOFS		0x084		/* words: Y [15:0], C [31:16] */
#define VENC_REC_LOFS		0x088		/* words: Y [15:0], C [31:16] */
#define VENC_SRCOUT_LOFS	0x08C
#define VENC_SIDE_LOFS		0x090
#define VENC_QPMAP_LOFS		0x094		/* words */
#define VENC_FRAME_TO		0x09C		/* [23:0] the picture's time-out (h26x_getHWFrameTOCnt) */
#define VENC_FUNC0		0x0A0
#define VENC_FUNC1		0x0A4
#define VENC_SEQ0		0x0A8		/* display width [15:0], height [31:16] */
#define VENC_SEQ1		0x0AC		/* width [15:0], height, 16-aligned [31:16] */
#define VENC_PIC		0x0B4
#define VENC_QP0		0x0B8		/* slice QP [5:0], Cb ofs [13:8], Cr ofs [21:16] */
#define VENC_QP1		0x0BC		/* min QP [5:0], max QP [13:8] */
#define VENC_ILF0		0x0C0
#define VENC_ILF1		0x0C4		/* H.265: SAO chroma weights */
#define VENC_AEAD		0x0C8
#define VENC_DSF		0x0CC		/* H.265: col MV distance scale */
#define VENC_GDR0		0x0D0		/* GDR: bit 0 on, 1 QP on, [7:2] QP; H.265 [31:16] CTB rows */
#define VENC_GDR1		0x0D4		/* GDR rows: start [15:0], end [31:16] */
#define VENC_RRC0		0x12C		/* row RC: bit 0 statistics, 1 on, weights, ranges */
#define VENC_RRC1		0x130		/* QP, min, max, start; 0x134.. targets, history */
#define VENC_RRC_COEFF1		0x568
#define VENC_AQ0		0x174		/* AQ: on, IC2, strength, delta QP range */
#define VENC_AQ1		0x178		/* Aslog2, depth, plane */
#define VENC_AQ_TH		0x17C		/* 15 words, two 10-bit thresholds each */
#define VENC_AQ_MODE		0x1B8		/* mode; H.265 32x32 / 16x16 strengths */
#define VENC_SCD		0x1C0		/* H.265: written at sequence set-up */
#define VENC_ROI0		0x1E0		/* bit 0 any ROI, [19:16] windows (10) */
#define VENC_ROI_WIN(i)		(0x1E4 + 8 * (i))	/* start x/y [8:0] [20:12], QP [29:24]; end, mode [31:24] */
#define VENC_RDO0		0x234
#define VENC_RDO1		0x238
#define VENC_OSG_MASK		0x400		/* mask: [2:1] on, 3 any, [11:4] windows, mosaic [23:16] [31:24] */
#define VENC_MASK_WIN(i)	(0x404 + 36 * (i))	/* set-up, then 4 edges x 2 words */
#define VENC_MASK_PAL(i)	(0x524 + 4 * (i))	/* Y [7:0], Cb [15:8], Cr [23:16] */
#define VENC_OSG_WIN(i)		(0x600 + 36 * (i))	/* 9 words a window */
#define VENC_OSG_RGB(i)		(0xA88 + 4 * (i))	/* RGB to YUV rows */
#define VENC_TILE0		0x550		/* H.265 tiles */
#define VENC_TILE_W		0x554

/* debug and report */
#define VENC_DBG_SEL		0xD00		/* [15:8] debug select */
#define VENC_DBG2		0xD08		/* select 0: bitstream pointer */
#define VENC_REPORT		0xD14		/* 85 words, see venc_codec.h */
#ifndef VENC_REPORT_WORDS
#define VENC_REPORT_WORDS	85
#endif

/* link-list commands: op [31:28], job [27:20], offset / 4 [19:8], count [7:0] */
#define LL_CMD(op, job, off, cnt) \
	(((u32)(op) << 28) | (((u32)(job) & 0xff) << 20) | \
	 ((((u32)(off) >> 2) & 0xfff) << 8) | ((u32)(cnt) & 0xff))
#define LL_OP_START		0x0
#define LL_OP_WRITE		0x1
#define LL_OP_DUMP		0x2
#define LL_OP_END		0xF

/*
 * What differs on other chips (see VENC_CHIP_HDR), NA51103's values:
 * the image's parts a link list sends (h26xEnc_wrapLLCmd: offset, words),
 * the codec registers' offset in the device's window, H.264's FUNC_CFG0
 * bit 26, PIC_CFG bit 9 ("first pictures"), the widest picture that
 * takes H.264's wide search range, TMNR, the clocks, names.
 */
#ifndef VENC_LL_PARTS
#define VENC_LL_PARTS \
	{ 0x020, 140 }, { 0x400, 81 }, { 0x550, 32 }, { 0x600, 255 }, \
	{ 0x9FC, 54 }, { 0x1000, 143 }
#endif
#ifndef VENC_REG_OFS
/*
 * the codec's registers sit 0x3000 into the window, a wrapper at 0
 * (h26x_open: codec = window + 0x3000; h26x_init_wrapper), as NA51068's
 */
#define VENC_REG_OFS		0x3000
#define VENC_WRP_CODEC_EN	0x000
#define VENC_WRP_1_CFG		0x014
#define VENC_WRP_1_CACHE	0x020
#endif
#ifndef VENC_H264_FUNC0_B26
#define VENC_H264_FUNC0_B26	1
#endif
#ifndef VENC_PIC_FIRST
#define VENC_PIC_FIRST		1
#endif
#ifndef VENC_H264_WIDE_MAX
#define VENC_H264_WIDE_MAX	2176
#endif
#ifndef VENC_HAS_TMNR
#define VENC_HAS_TMNR		1
#endif
#ifndef VENC_OF_COMPAT
#define VENC_OF_COMPAT		"nvt,venc"
#endif
#ifndef VENC_PROC_DIR
#define VENC_PROC_DIR		"kdrv_venc"
#endif
#ifndef VENC_DRV_NAME
#define VENC_DRV_NAME		"kdrv_venc"
#endif
#ifndef VENC_MOD_NAME
#define VENC_MOD_NAME		"open_kdrv_venc"
#endif
#ifndef VENC_PROC_TITLE
#define VENC_PROC_TITLE		"open_kdrv_venc: NA51103 H.264/H.265 encoder"
#endif

#endif
