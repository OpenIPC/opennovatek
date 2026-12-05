/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The NA51103 AI engines' control registers: what open_kdrv_ai needs to
 * run a link list on each (docs/ai.md, "The engines"). Offsets and bits
 * are the vendor kdrv_ai 01.04's (its cnn_ll_enable, cnn_set_dmain_lladdr,
 * cnn_get_engine_idle, ... and the nue / nue2 ones), checked against the
 * register headers of Novatek's GPL kdrv_ai: cnn_reg.h / nue_reg.h of the
 * NT9856x SDK (rtos tree), nue2_eng_int_reg.h of the NT98533 one. Free of
 * kernel calls (host-tested).
 */
#ifndef _KDRV_AI_REGS_H_
#define _KDRV_AI_REGS_H_

/* control (0x000) on all three */
#define KAI_CTRL		0x000
#define KAI_CTRL_SW_RST		(1u << 0)
#define KAI_CTRL_START		(1u << 1)
#define KAI_CTRL_LL_FIRE	(1u << 28)

/* interrupt status / enable bits on all three */
#define KAI_INT_FRM_DONE	(1u << 0)
#define KAI_INT_LLEND		(1u << 8)
#define KAI_INT_LLERROR		(1u << 9)
#define KAI_INT_LLJOBEND	(1u << 10)
#define KAI_INT_LL		(KAI_INT_LLEND | KAI_INT_LLERROR)

struct kai_eng_desc {
	const char *name;
	unsigned int res;	/* the "nvt,kdrv_ai" node's reg / interrupt index */
	unsigned int inte, ints;
	unsigned int ll_addr, ll_base, ll_term;
	unsigned int dma;	/* DMA disable [0], idle bit below */
	unsigned int idle_bit;
	unsigned int ll_msb, ll_base_msb;	/* address bits 35:32, 0: none */
	const char *clk;	/* the board tree's clock */
	int sram;		/* nvt_disable_sram_shutdown() id (plat-na51103 nvt-sramctl.h) */
};

/* in the node's order: NUE, NUE2, CNN */
#define KAI_RES_NUE		0
#define KAI_RES_NUE2		1
#define KAI_RES_CNN		2

static const struct kai_eng_desc kai_eng_desc[3] = {
	/* KDRV_AI_ENG_CNN */
	{ "CNN", KAI_RES_CNN, 0x008, 0x00C, 0x040, 0x204, 0x1F8, 0x214, 16,
	  0x254, 0x260, "f0400000.ai", 13 },
	/* KDRV_AI_ENG_NUE */
	{ "NUE", KAI_RES_NUE, 0x038, 0x03C, 0x024, 0x1CC, 0x1C8, 0x1AC, 15,
	  0, 0, "f0420000.ai", 14 },
	/* KDRV_AI_ENG_NUE2 */
	{ "NUE2", KAI_RES_NUE2, 0x03C, 0x040, 0x014, 0x09C, 0x094, 0x0F0, 31,
	  0, 0, "f0430000.ai", 15 },
};

#endif
