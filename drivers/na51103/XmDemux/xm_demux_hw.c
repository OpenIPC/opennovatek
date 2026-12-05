// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmDemux: NA51103 hardware access.
 *
 * - GPIO mode of a pin: one bit in the TOP GPIO-select registers
 *   (TOP + 0xa0.., 1 = GPIO). The 5.10 pinctrl driver has no API for a
 *   single pin, so the bits are set here directly; TOP is mapped again
 *   from the "nvt,nvt_top" node (the pinctrl driver owns the region, so
 *   no request_mem_region).
 * - Function groups: nvt_pinmux_capture()/nvt_pinmux_update().
 * - Pull and drive: pad_{get,set}_pull_updown(), pad_{get,set}_drivingsink().
 */
#include <linux/bits.h>
#include <linux/build_bug.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/spinlock.h>

#include <plat/pad.h>
#include <plat/top.h>

#include <nvt_abi.h>

#include "xm_demux_core.h"
#include "xm_demux_hw.h"

/*
 * Fallback if the DT has no TOP node: the register blocks sit at
 * 0xf000_0000 in AArch32 and at 0x2_f000_0000 in AArch64 (the stock
 * 64-bit tree's top@2,f0010000).
 */
#define XM_TOP_PHYS	((phys_addr_t)NVT_ABI(0xf0010000ULL, 0x2f0010000ULL))
#define XM_TOP_SIZE	0x1000

static void __iomem *xm_top;
static DEFINE_SPINLOCK(xm_top_lock);

static int xm_hw_gpio_select(void *ctx, const struct xm_demux_pin *pin)
{
	unsigned long flags;
	u32 val;

	spin_lock_irqsave(&xm_top_lock, flags);
	val = readl(xm_top + pin->top_reg);
	writel(val | BIT(pin->top_bit), xm_top + pin->top_reg);
	spin_unlock_irqrestore(&xm_top_lock, flags);
	return 0;
}

static int xm_hw_gpio_selected(void *ctx, const struct xm_demux_pin *pin,
			       u32 *sel)
{
	*sel = (readl(xm_top + pin->top_reg) >> pin->top_bit) & 1;
	return 0;
}

static int xm_hw_mux_set(void *ctx, int func, u32 config)
{
	PIN_GROUP_CONFIG cfg = { .pin_function = func, .config = config };

	return nvt_pinmux_update(&cfg, 1) ? -EIO : 0;
}

static int xm_hw_mux_get(void *ctx, int func, u32 *config)
{
	PIN_GROUP_CONFIG cfg = { .pin_function = func, .config = 0 };

	if (nvt_pinmux_capture(&cfg, 1))
		return -EIO;
	*config = cfg.config;
	return 0;
}

static int xm_hw_pull_set(void *ctx, unsigned int pad, int pull)
{
	return pad_set_pull_updown(pad, pull) ? -EINVAL : 0;
}

static int xm_hw_pull_get(void *ctx, unsigned int pad, int *pull)
{
	PAD_PULL val;

	if (pad_get_pull_updown(pad, &val))
		return -EINVAL;
	*pull = val;
	return 0;
}

static int xm_hw_drive_set(void *ctx, unsigned int ds, int level)
{
	return pad_set_drivingsink(ds, level) ? -EINVAL : 0;
}

static int xm_hw_drive_get(void *ctx, unsigned int ds, u32 *level)
{
	PAD_DRIVINGSINK val;

	if (pad_get_drivingsink(ds, &val))
		return -EINVAL;
	*level = val;
	return 0;
}

const struct xm_demux_hw xm_demux_hw_na51103 = {
	.gpio_select	= xm_hw_gpio_select,
	.gpio_selected	= xm_hw_gpio_selected,
	.mux_set	= xm_hw_mux_set,
	.mux_get	= xm_hw_mux_get,
	.pull_set	= xm_hw_pull_set,
	.pull_get	= xm_hw_pull_get,
	.drive_set	= xm_hw_drive_set,
	.drive_get	= xm_hw_drive_get,
};

int xm_demux_hw_init(void)
{
	struct device_node *np;

	/* our tables must agree with the Novatek headers */
	BUILD_BUG_ON(PIN_FUNC_UART != 0 || PIN_FUNC_VCAPINT != 12 ||
		     PIN_FUNC_MAX != XM_DEMUX_MUX_FUNCS);
	BUILD_BUG_ON(PAD_PULLDOWN != XM_PAD_PULLDOWN ||
		     PAD_PULLUP != XM_PAD_PULLUP || PAD_KEEPER != XM_PAD_KEEPER);
	BUILD_BUG_ON(PAD_PIN_CGPIO0 != 0x000 || PAD_PIN_JGPIO0 != 0x020 ||
		     PAD_PIN_PGPIO0 != 0x040 || PAD_PIN_EGPIO0 != 0x100 ||
		     PAD_PIN_DGPIO0 != 0x0c0 || PAD_PIN_SGPIO0 != 0x140 ||
		     PAD_PIN_SGPIO35 != 0x140 + 2 * 35);
	BUILD_BUG_ON(PAD_DS_CGPIO0 != 0x280 || PAD_DS_JGPIO0 != 0x2c0 ||
		     PAD_DS_PGPIO0 != 0x300 || PAD_DS_EGPIO0 != 0x480 ||
		     PAD_DS_DGPIO0 != 0x400 || PAD_DS_SGPIO35 != 0x500 + 4 * 35);

	np = of_find_compatible_node(NULL, NULL, "nvt,nvt_top");
	if (np) {
		xm_top = of_iomap(np, 0);
		of_node_put(np);
	}
	if (!xm_top) {
		phys_addr_t top = XM_TOP_PHYS;

		pr_warn("xm_demux: no nvt,nvt_top node, using TOP at %pa\n",
			&top);
		xm_top = ioremap(top, XM_TOP_SIZE);
	}
	return xm_top ? 0 : -ENOMEM;
}

void xm_demux_hw_exit(void)
{
	if (xm_top)
		iounmap(xm_top);
	xm_top = NULL;
}
