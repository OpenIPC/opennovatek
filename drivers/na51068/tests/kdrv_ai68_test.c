// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kdrv_ai on NA51068: the user link-list ABI (the
 * NT9832x SDK's ai_ioctl.h numbers and kdrv_ai.h layouts, the version
 * string) and the engines' register table, against the "nvt,kdrv_ai"
 * node's windows (NUE 0xFECC0000 + 0x1F8, NUE2 0xFEC20000 + 0xF4, CNN
 * 0xFEC40000 + 0x218): every register the driver touches is inside its
 * engine's window.
 */
#define CHIP_NA51068
#include "host.h"
#include <kflow_ai/kflow_ai_net_abi.h>
#include <kdrv_ai/kdrv_ai_ll.h>
#include "../../na51103/kdrv_ai/kdrv_ai_regs.h"

static void test_abi(void)
{
	char *e;
	unsigned long maj, min;

	/* ai_ioctl.h: _VOS_IOWR('M', n, void *) on a 32-bit ARM */
	CHECK_EQ(AI_IOC_OPEN, 0xc0044d07);
	CHECK_EQ(AI_IOC_CLOSE, 0xc0044d08);
	CHECK_EQ(AI_IOC_SET_MODE, 0xc0044d0a);
	CHECK_EQ(AI_IOC_SET_LL, 0xc0044d0c);
	CHECK_EQ(AI_IOC_TRIGGER, 0xc0044d10);
	CHECK_EQ(AI_IOC_SET_MAP_ADDR, 0xc0044d13);
	CHECK_EQ(AI_IOC_ENG_INIT, 0xc0044d15);
	CHECK_EQ(AI_IOC_ENG_UNINIT, 0xc0044d16);
	CHECK_EQ(AI_IOC_GET_VER, 0xc0044d24);	/* 36: 35 is NUE2_IOC_GET_PARM_SIZE */
	/* AI_DRV_MAP_MEMINFO {AI_DRV_MAP_MEM, net_id}, ... every field a word */
	CHECK_EQ(sizeof(AI_DRV_MAP_MEMINFO), 20);
	CHECK_EQ(sizeof(AI_DRV_MODEINFO), 12);
	CHECK_EQ(sizeof(AI_DRV_LL_HEAD), 16);	/* LL_SUPPORT_FIRST_LAYER 1: eng */
	CHECK_EQ(sizeof(AI_DRV_LLINFO), 16);
	CHECK_EQ(sizeof(AI_DRV_TRIGINFO), 20);
	CHECK_EQ(AI_TRIG_MODE_LL, 1);
	CHECK_EQ(KDRV_AI_ENG_CNN, 0);
	CHECK_EQ(KDRV_AI_ENG_NUE, 1);
	CHECK_EQ(KDRV_AI_ENG_NUE2, 2);
	CHECK_EQ(KDRV_AI_ENG_CNN2, 3);
	/* kdrv_ai_version.h, "MM.mm.rest" in hex */
	CHECK(!strcmp(KDRV_AI_IMPL_VERSION, "01.11.2104270"));
	maj = strtoul(KDRV_AI_IMPL_VERSION, &e, 16);
	min = strtoul(e + 1, &e, 16);
	CHECK_EQ(maj, 1);
	CHECK_EQ(min, 0x11);
	CHECK(sizeof(KDRV_AI_IMPL_VERSION) <= 32);
}

/* the board tree's reg sizes, by the node's index */
static const unsigned int win[3] = {
	[KAI_RES_NUE] = 0x1F8, [KAI_RES_NUE2] = 0xF4, [KAI_RES_CNN] = 0x218,
};

static int in_win(const struct kai_eng_desc *d, unsigned int off)
{
	return off % 4 == 0 && off + 4 <= win[d->res];
}

static void test_regs(void)
{
	const struct kai_eng_desc *c = &kai_eng_desc[KDRV_AI_ENG_CNN];
	const struct kai_eng_desc *n = &kai_eng_desc[KDRV_AI_ENG_NUE];
	const struct kai_eng_desc *n2 = &kai_eng_desc[KDRV_AI_ENG_NUE2];
	unsigned int i;

	for (i = 0; i < 3; i++) {
		const struct kai_eng_desc *d = &kai_eng_desc[i];

		CHECK(in_win(d, KAI_CTRL));
		CHECK(in_win(d, d->inte));
		CHECK(in_win(d, d->ints));
		CHECK(in_win(d, d->ll_addr));
		CHECK(in_win(d, d->ll_term));
		CHECK(in_win(d, d->dma));
		CHECK(in_win(d, d->idle));
		CHECK(d->idle_bit < 32);
		/* no list base, no address bits 35:32 */
		CHECK_EQ(d->ll_base, 0);
		CHECK_EQ(d->ll_msb, 0);
		CHECK_EQ(d->ll_base_msb, 0);
		CHECK_EQ(kai_eng_addr_limit(d), 1ull << 32);
		/* fire never clears what the driver sets with it */
		CHECK_EQ(d->fire_clr & (KAI_CTRL_LL_FIRE | KAI_CTRL_SW_RST), 0);
	}
	CHECK_EQ(c->res, KAI_RES_CNN);
	CHECK_EQ(n->res, KAI_RES_NUE);
	CHECK_EQ(n2->res, KAI_RES_NUE2);
	/* cnn_reg.h: INTE 0x008 / INTS 0x00C, DRAM_SAI8 (list) 0x040 */
	CHECK_EQ(c->inte, 0x008);
	CHECK_EQ(c->ints, 0x00C);
	CHECK_EQ(c->ll_addr, 0x040);
	CHECK_EQ(c->ll_term, 0x1F8);
	/* AXI disable 0x214 [0]; idle AXI_BUS_IDLE 0x214 [16] (measured: 0x1FC [15] stays 0) */
	CHECK_EQ(c->dma, 0x214);
	CHECK_EQ(c->idle, 0x214);
	CHECK_EQ(c->idle_bit, 16);
	/* cnn_ll_enable(1): LL_FIRE with CNN_SRAMCTRL [25:24] cleared */
	CHECK_EQ(c->fire_clr, 3u << 24);
	/* nue_reg.h */
	CHECK_EQ(n->inte, 0x038);
	CHECK_EQ(n->ints, 0x03C);
	CHECK_EQ(n->ll_addr, 0x024);
	CHECK_EQ(n->ll_term, 0x1C8);
	CHECK_EQ(n->dma, 0x1AC);
	CHECK_EQ(n->idle, 0x1AC);
	CHECK_EQ(n->idle_bit, 15);
	/* nue2_reg.h (NT98520): terminate 0x090, AXI_DIS / AXI_CH_IDLE 0x0F0 */
	CHECK_EQ(n2->inte, 0x03C);
	CHECK_EQ(n2->ints, 0x040);
	CHECK_EQ(n2->ll_addr, 0x014);
	CHECK_EQ(n2->ll_term, 0x090);
	CHECK_EQ(n2->dma, 0x0F0);
	CHECK_EQ(n2->idle, 0x0F0);
	CHECK_EQ(n2->idle_bit, 31);
	/* plat-na51068 nvt-sramctl.h: CNN_SD 4, NUE_SD 5, NUE2_SD 6 */
	CHECK_EQ(c->sram, 4);
	CHECK_EQ(n->sram, 5);
	CHECK_EQ(n2->sram, 6);
	CHECK(!strcmp(KAI_CLK_PLL, "pll2"));
	CHECK_EQ(KAI_CNN_SHARED_SRAM, 0);
	CHECK_EQ(KAI_CLK_REQUIRED, 1);
	/* the list interrupts: LLEND [8], LLERROR [9] on all three */
	CHECK_EQ(KAI_INT_LL, 0x300);
}

int main(void)
{
	test_abi();
	test_regs();
	TEST_DONE();
}
