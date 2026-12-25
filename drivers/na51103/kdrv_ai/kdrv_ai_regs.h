/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The AI engines' control registers: what open_kdrv_ai needs to run a
 * link list on each (docs/ai.md, "The engines"), per SoC.
 *
 * NA51103: offsets and bits are the vendor kdrv_ai 01.04's (its
 * cnn_ll_enable, cnn_set_dmain_lladdr, cnn_get_engine_idle, ... and the
 * nue / nue2 ones), checked against the register headers of Novatek's GPL
 * kdrv_ai: cnn_reg.h / nue_reg.h of the NT9856x SDK (rtos tree),
 * nue2_eng_int_reg.h of the NT98533 one.
 *
 * NA51068 (CHIP_NA51068): the register headers of the NT9832x SDK's
 * kdrv_ai 01.11 (cnn_reg.h, nue_reg.h, nue2_reg.h, Novatek, GPL) and what
 * its cnn / nue / nue2 objects write. The CNN and NUE are NA51103's but
 * for the control block: no list base (CNN 0x204 is reserved, and no
 * vendor call writes NUE's 0x1CC) and no address bits 35:32. List fire
 * also clears CNN_SRAMCTRL (0x000 [25:24]), as the vendor's
 * cnn_ll_enable(). The NUE2 is the NT98520's:
 * terminate at 0x090, no list base.
 *
 * Free of kernel calls (host-tested).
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
	unsigned int ll_addr, ll_base, ll_term;	/* ll_base 0: none */
	unsigned int dma;	/* DMA (AXI) disable: bit 0 */
	unsigned int idle, idle_bit;	/* the engine idle once the DMA is off */
	unsigned int ll_msb, ll_base_msb;	/* address bits 35:32, 0: none */
	unsigned int fire_clr;	/* control bits list fire clears */
	int sram;		/* nvt_disable_sram_shutdown() id (plat's nvt-sramctl.h) */
};

/* in the node's order: NUE, NUE2, CNN */
#define KAI_RES_NUE		0
#define KAI_RES_NUE2		1
#define KAI_RES_CNN		2

#ifdef CHIP_NA51068

#define KAI_SOC			"NA51068"
/*
 * all three engines' clocks hang off PLL2 (na51068-clk.c), which the
 * kernel registers without reprogramming it
 */
#define KAI_CLK_PLL		"pll2"
/* no CNN shared SRAM mux */
#define KAI_CNN_SHARED_SRAM	0
/*
 * The engines boot in reset with their bus clocks gated (CG 0x50, 0x60,
 * 0x74); the clock's prepare and enable release and ungate them. An
 * engine whose clock cannot be had is not touched: its registers might
 * not answer.
 */
#define KAI_CLK_REQUIRED	1

static const struct kai_eng_desc kai_eng_desc[3] = {
	/*
	 * KDRV_AI_ENG_CNN: idle is AXI_BUS_IDLE (0x214 [16]), as on NA51103.
	 * The SDK's cnn_reset waits for CNN_IDLE (0x1FC [15]) instead, but on
	 * an NT98321 that bit stays 0 with the AXI disabled and the engine
	 * idle (0x1FC 0x00B10000) while 0x214 [16] is 1.
	 */
	{ "CNN", KAI_RES_CNN, 0x008, 0x00C, 0x040, 0, 0x1F8, 0x214, 0x214, 16,
	  0, 0, 3u << 24, 4 },
	/* KDRV_AI_ENG_NUE */
	{ "NUE", KAI_RES_NUE, 0x038, 0x03C, 0x024, 0, 0x1C8, 0x1AC, 0x1AC, 15,
	  0, 0, 0, 5 },
	/* KDRV_AI_ENG_NUE2: AXI_DIS and AXI_CH_IDLE in AXI_REGISTER0 */
	{ "NUE2", KAI_RES_NUE2, 0x03C, 0x040, 0x014, 0, 0x090, 0x0F0, 0x0F0, 31,
	  0, 0, 0, 6 },
};

#else

#define KAI_SOC			"NA51103"
#define KAI_CLK_PLL		"pll8"
/* the CNN's working SRAM behind the cnn_shared_sram clock mux */
#define KAI_CNN_SHARED_SRAM	1
#define KAI_CLK_REQUIRED	0

static const struct kai_eng_desc kai_eng_desc[3] = {
	/* KDRV_AI_ENG_CNN */
	{ "CNN", KAI_RES_CNN, 0x008, 0x00C, 0x040, 0x204, 0x1F8, 0x214, 0x214, 16,
	  0x254, 0x260, 0, 13 },
	/* KDRV_AI_ENG_NUE */
	{ "NUE", KAI_RES_NUE, 0x038, 0x03C, 0x024, 0x1CC, 0x1C8, 0x1AC, 0x1AC, 15,
	  0, 0, 0, 14 },
	/* KDRV_AI_ENG_NUE2 */
	{ "NUE2", KAI_RES_NUE2, 0x03C, 0x040, 0x014, 0x09C, 0x094, 0x0F0, 0x0F0, 31,
	  0, 0, 0, 15 },
};

#endif

/* the highest list address an engine takes, plus one */
static inline unsigned long long kai_eng_addr_limit(const struct kai_eng_desc *d)
{
	return d->ll_msb ? 1ull << 36 : 1ull << 32;
}

#endif
