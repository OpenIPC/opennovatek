// SPDX-License-Identifier: GPL-2.0
/*
 * open_h26xenc: what NA51068's encoder needs past the NA51103 driver it
 * shares: the wrapper in front of the codec registers (h26x_initWrap),
 * the three clocks (h26xenc_clk_on) and NA51068's module parameter.
 */
#include <linux/clk.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include "venc68_chip.h"

static unsigned int h26x_enc_disable_rotation;
module_param(h26x_enc_disable_rotation, uint, 0444);
MODULE_PARM_DESC(h26x_enc_disable_rotation, "disable rotation (accepted, not used)");

/* h26x_initWrap: codec enable, the wrapper's DMA and cache set-up */
void venc68_wrapper_init(void __iomem *base)
{
	writel(0x1000, base + VENC68_WRP_CODEC_EN);
	writel(0x1f, base + VENC68_WRP_1_CFG);
	writel(0x1000, base + VENC68_WRP_1_CACHE);
}

/*
 * The vendor turns on "venc_aclk", "venc_mclk" and "venc_pclk"
 * (drivers/clk/novatek/na51068-clk.c).  The shared code gates the one it
 * is given by name (aclk); the other two stay on while the driver is
 * bound.
 */
static struct clk *venc68_clk[2];

void venc68_clocks_get(struct venc_engine *e, char *name)
{
	static const char * const names[2] = { "venc_mclk", "venc_pclk" };
	unsigned int i;

	(void)e;
	strcpy(name, "venc_aclk");
	for (i = 0; i < 2; i++) {
		struct clk *c = clk_get(NULL, names[i]);

		if (IS_ERR(c)) {
			pr_info("h26xenc: no clock %s, running without\n", names[i]);
			continue;
		}
		if (clk_prepare_enable(c)) {
			clk_put(c);
			continue;
		}
		venc68_clk[i] = c;
	}
}

void venc68_clocks_put(void)
{
	unsigned int i;

	for (i = 0; i < 2; i++) {
		if (!venc68_clk[i])
			continue;
		clk_disable_unprepare(venc68_clk[i]);
		clk_put(venc68_clk[i]);
		venc68_clk[i] = NULL;
	}
}
