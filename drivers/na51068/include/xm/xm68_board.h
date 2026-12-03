/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 board glue shared by the Xiongmai extdrv replacements
 * (open_fvideo, open_at24c, open_rtc_BM, open_es8310).
 *
 * - Which chip the board carries. Xiongmai builds one firmware per chip and
 *   ships per-chip module variants (rtc_BM.ko's "rtc_BM_323" build, fvideo.ko
 *   with two or four decoders) without parameters; here one module serves
 *   both and asks the board's device tree, whose /nvt_info/BIN_NAME is
 *   "FW98321A" or "FW98323A" (Novatek's firmware name for the chip).
 * - The few TOP/PAD calls of the 4.9 kernel (plat-na51068/top.h, pad.h) the
 *   drivers need. Those headers pull in the SDK's type headers, which clash
 *   with ours, so the prototypes are repeated here with the same layouts.
 */
#ifndef XM68_BOARD_H
#define XM68_BOARD_H

#include <linux/of.h>
#include <linux/string.h>
#include <linux/types.h>

enum xm68_chip {
	XM68_CHIP_UNKNOWN = 0,
	XM68_CHIP_NT98321 = 98321,
	XM68_CHIP_NT98323 = 98323,
};

/* The chip named by the device tree's /nvt_info/BIN_NAME ("FW9832xA"). */
static inline enum xm68_chip xm68_board_chip(void)
{
	struct device_node *np = of_find_node_by_path("/nvt_info");
	const char *bin = NULL;
	enum xm68_chip chip = XM68_CHIP_UNKNOWN;

	if (!np)
		return chip;
	if (!of_property_read_string(np, "BIN_NAME", &bin) && bin) {
		if (!strncmp(bin, "FW98323", 7))
			chip = XM68_CHIP_NT98323;
		else if (!strncmp(bin, "FW98321", 7))
			chip = XM68_CHIP_NT98321;
	}
	of_node_put(np);
	return chip;
}

/* plat-na51068/top.h: PIN_GROUP_CONFIG and the pinmux calls */
struct xm68_pinmux {
	u32 pin_function;	/* PIN_FUNC */
	u32 config;
};

#define XM68_PIN_FUNC_I2C	1	/* PIN_FUNC_I2C */
#define XM68_PIN_FUNC_EXTCLK	4	/* PIN_FUNC_EXTCLK */
#define XM68_PIN_FUNC_SSP	5	/* PIN_FUNC_SSP */

#define XM68_EXTCLK_CH0_1ST	0x01	/* EXT0CLK on X_EXT0_CLK */
#define XM68_EXTCLK_CH1_1ST	0x10	/* EXT1CLK on X_EXT1_CLK */

int nvt_pinmux_capture(struct xm68_pinmux *pinmux, int count);
int nvt_pinmux_update(struct xm68_pinmux *pinmux, int count);

/* plat-na51068/pad.h: driving strength of a pad */
#define XM68_PAD_X_EXT0_CLK	35	/* PAD_X_EXT0_CLK */
#define XM68_PAD_X_EXT1_CLK	36	/* PAD_X_EXT1_CLK */
#define XM68_PAD_DRIVE_12MA	2	/* PAD_DRIVINGSINK_12MA */

int pad_set_drivingsink(u32 pin, u32 driving);

/*
 * Read-modify-write of one pinmux function group: or_mask is set and
 * and_mask kept (and_mask = 0 replaces the group's configuration).
 */
static inline int xm68_pinmux_rmw(u32 func, u32 and_mask, u32 or_mask)
{
	struct xm68_pinmux p = { .pin_function = func };
	int ret = nvt_pinmux_capture(&p, 1);

	if (ret)
		return ret;
	p.config = (p.config & and_mask) | or_mask;
	return nvt_pinmux_update(&p, 1);
}

#endif
