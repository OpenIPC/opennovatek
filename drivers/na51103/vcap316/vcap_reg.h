/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VCAP316 register map (NA51103, block at 0xF0700000), from
 * docs/vcap316-hw.md. Offsets are from the block base; B = ch * stride.
 * The chip's per-channel layout (stride, where the blocks from the source
 * crop on and the LL pointers sit) is in kflow_videocapture/vcap316_chip.h.
 */
#ifndef _VCAP316_REG_H_
#define _VCAP316_REG_H_

#include <kflow_videocapture/vcap316_chip.h>

#define VCAP_CH_MAX		16
#define VCAP_VI_MAX		4
#define VCAP_PATH_MAX		4
#define VCAP_CH_BASE(ch)	((ch) * VCAP_CH_STRIDE)

/* per-channel block, offsets in B; VCAP_CH_H() moves an NA51103 offset of 0x68 or more */
#define VCAP_CH_H(off)			((off) + VCAP_CH_HI)
#define CH_SUBCH(p)		(0x000 + (p) * 2)	/* halfword */
#define CH_SD_OUT(p)		(0x008 + (p) * 4)
#define CH_DMA_W(p)		(0x018 + ((p) / 2) * 4)	/* halfword per path */
#define CH_DMA_CW(p)		(0x020 + ((p) / 2) * 4)
#define CH_MASK_X(w)		(0x028 + (w) * 8)
#define CH_MASK_Y(w)		(0x02c + (w) * 8)
#define CH_SC_X(p)		VCAP_CH_H(0x068 + (p) * 8)
#define CH_SC_Y(p)		VCAP_CH_H(0x06c + (p) * 8)
#define CH_SD_CTRL(p)		VCAP_CH_H(0x088 + (p) * 0x20)
#define CH_SD_STEP(p)		VCAP_CH_H(0x08c + (p) * 0x20)
#define CH_SD_DIV(p)		VCAP_CH_H(0x090 + (p) * 0x20)
#define CH_SD_AVG(p)		VCAP_CH_H(0x094 + (p) * 0x20)
#define CH_SD_HCOEF(p, i)	VCAP_CH_H(0x098 + (p) * 0x20 + (i) * 4)
#define CH_SD_VCOEF(p, i)	VCAP_CH_H(0x0a0 + (p) * 0x20 + (i) * 4)
#define CH_MD(off)		VCAP_CH_H(off)		/* MD block, NA51103 offsets 0x138..0x18F */
#define CH_MD_BASE		CH_MD(0x138)
#define CH_MD_END		CH_MD(0x190)
#define CH_TC_X(p)		VCAP_CH_H(0x190 + (p) * 8)
#define CH_TC_Y(p)		VCAP_CH_H(0x194 + (p) * 8)
#define CH_DMA_BASE		VCAP_CH_H(0x1b0)
#define CH_DMA_ADDR0(p)		VCAP_CH_H(0x1b0 + (p) * 0x10)
#define CH_DMA_ADDR1(p)		VCAP_CH_H(0x1b4 + (p) * 0x10)
#define CH_DMA_SKIP(p)		VCAP_CH_H(0x1b8 + (p) * 0x10)
#define CH_DMA_UVOFS(p)		VCAP_CH_H(0x1bc + (p) * 0x10)
#define CH_MD_DMA(i)		VCAP_CH_H(0x1f0 + (i) * 4)
#define CH_EXT_V(p)		VCAP_CH_H(0x200 + (p) * 8)
#define CH_EXT_H(p)		VCAP_CH_H(0x204 + (p) * 8)
#define CH_LL_CUR(p)		(VCAP_CH_LL + (p) * 2)	/* halfword */
#define CH_LL_NEXT(p)		(VCAP_CH_LL + 8 + (p) * 2)	/* halfword */

/* SUBCH halfword bits */
#define SUBCH_BYPASS		(1 << 0)
#define SUBCH_RUN		(1 << 1)
#define SUBCH_FIELD		(1 << 3)	/* [inf] set for interlaced input */
#define SUBCH_SCE		(1 << 8)
#define SUBCH_YUV420		(1 << 11)
#define SUBCH_DMA_BLOCK		(1 << 12)
#define SUBCH_EXT		(1 << 14)

/* VI ports */
#define VI_BASE(vi)		(0x6000 + (vi) * 0x28)
#define VI_CTRL(vi)		(VI_BASE(vi) + 0x00)
#define VI_CH_CFG(vi, s)	(VI_BASE(vi) + 0x08 + (s) * 8)
#define VI_CH_SIZE(vi, s)	(VI_BASE(vi) + 0x0c + (s) * 8)
#define VI_CTRL_DEFAULT		0x00080000
#define VI_CTRL_DEMUX_RST	(3 << 4)
#define VI_CH_CFG_MEASURE	(1 << 10)

#define VI_CLK_DLY		0x6200	/* one byte per XCAP clock */
#define VI_MUX(vi)		(0x6208 + (vi) * 4)
#define VCAP_PALETTE(i)		(0x6300 + (i) * 4)

/* global control */
#define GCTRL0			0x6400
#define GCTRL0_SW_RESET		(1 << 2)
#define GCTRL0_TIMER_GATING	(1 << 3)
#define GCTRL0_FRMCNT_MASK	(0x1f << 8)
#define GCTRL0_LL_LATCH		(1 << 25)
#define GCTRL0_WAIT_MD_DONE	(1 << 26)
#define GCTRL0_MD_TIMESTAMP	(1 << 27)
#define GCTRL1			0x6404
#define GCTRL1_DMA_STOP_REQ	(7 << 8)
#define GCTRL1_DEV_MODE_MASK	(3 << 20)
#define GCTRL1_DEV_MODE_LLI	(1 << 20)
#define GCTRL1_CAPTURE_EN	(1 << 24)
#define GCTRL1_PATGEN_EN	(1 << 25)
#define GCTRL1_SINGLE_FIRE	(1 << 28)
#define CH_EN			0x6408
#define PATH_STOP(ch)		(0x6410 + ((ch) / 8) * 4)
#define PATH_STOP_BIT(ch, p)	(1u << (((ch) % 8) * 4 + (p)))
#define DMA0_BURST		0x6428
#define MD_EN			0x6438
#define MD_RESET		0x643c
#define DMA0_WM			0x6450
#define DMA1_WM			0x6454
#define DMA_WM_DEFAULT		0x40104010
#define TS_DIV			0x6458
#define TS_PRESET		0x645c
#define CH_MEM_SRC		0x6460
#define CH_MEM_ROLL		0x6464
#define SYNC_DIV		0x6468
#define PATGEN_CTRL		0x6480
#define PATGEN_SIZE		0x6484
#define PATGEN_FIX		0x6488
#define PATGEN_SEED		0x648c

/* status masks (1 = masked) and flags (write 1 to clear) */
#define STS_MASK_BASE		0x6500
#define STS_MASK_SYNC		0x654c
#define FLAG_BASE		0x6600
#define FLAG_DMA		0x6618
#define FLAG_DMA_STOPPED	0x00040404
#define FLAG_MD_RJAM		0x6620
#define FLAG_MD_WJAM		0x6624
#define FLAG_MD_SCENE		0x6628
#define FLAG_MD_TAMPER		0x662c
#define FLAG_MD_DONE		0x6630
#define FLAG_MD_DMA_DONE	0x6634
#define FLAG_FRAME_END		0x663c
#define FLAG_VI_NOCLK		0x6640
#define FLAG_LL_ERR		0x6644
#define FLAG_SYNC		0x664c
#define FLAG_SYNC_TICK		(1 << 16)
#define FLAG_TS_OVF		(1 << 17)
#define FLAG_6658		0x6658
#define FLAG_PATGEN		0x665c
#define FLAG_MEASURE		0x6664
#define LL_ID_MISMATCH		0x6674
#define MEASURE_RESULT(ch)	(0x6680 + (ch) * 4)
#define TS_NOW			0x6704
#define FLAG_6718		0x6718
#define CH_2ND_EN		0x6734
#define BW_REQ			0x6738
#define HW_VERSION		0x67d8
#define HW_CAPABILITY		0x67dc

/* LLI command SRAM: 0xE00 slots of 8 bytes (DATA, CTRL) */
#define LLI_BASE		0x10000
#define LLI_SLOTS		0xe00
#define LLI_SLOT_OFF(s)		(LLI_BASE + (s) * 8)

#define LLI_OP_NULL		0
#define LLI_OP_STATUS0		1
#define LLI_OP_UPDATE		2
#define LLI_OP_STATUS1		3
#define LLI_OP_NEXT_LLI		4
#define LLI_OP_NEXT_CMD		5

#endif /* _VCAP316_REG_H_ */
