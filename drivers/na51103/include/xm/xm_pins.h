/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103 GPIO groups as the Xiongmai drivers number them.
 *
 * XM names a pin "GPIO<group>_<num>" with a group index, not the Novatek
 * letter. The index order (C, J, P, E, D, S) is the vendor's; the Linux GPIO
 * number of a pin is linux_base + num, the same on the vendor 4.19 kernel
 * (XmGpio's own table) and on 5.10 (plat/nvt-gpio.h: C_GPIO(n) = n,
 * J_GPIO(n) = 0x20 + n, ...; gpio-nvt registers one chip at base 0).
 * See docs/pinmux-gpio.md.
 */
#ifndef XM_PINS_H
#define XM_PINS_H

#define XM_GPIO_GROUPS		6

struct xm_gpio_group {
	char letter;		/* Novatek group letter */
	unsigned char count;	/* pins in the group: num is 0..count-1 */
	unsigned short linux_base;	/* Linux GPIO number of pin 0 */
	unsigned short pad_base;	/* PAD_PIN_<x>GPIO0; pin n is pad_base + 2n */
	unsigned short ds_base;		/* PAD_DS_<x>GPIO0; pin n is ds_base + 4n */
	unsigned short top_sel;		/* TOP GPIO-select register of pins 0..31 */
};

static const struct xm_gpio_group xm_gpio_groups[XM_GPIO_GROUPS] = {
	/*        letter count linux  pad    ds     TOP */
	[0] = { 'C',  8, 0x00, 0x000, 0x280, 0xa0 },
	[1] = { 'J',  5, 0x20, 0x020, 0x2c0, 0xa4 },
	[2] = { 'P', 32, 0x40, 0x040, 0x300, 0xa8 },
	[3] = { 'E', 16, 0x60, 0x100, 0x480, 0xb0 },
	[4] = { 'D', 10, 0x80, 0x0c0, 0x400, 0xb4 },
	[5] = { 'S', 36, 0xa0, 0x140, 0x500, 0xc0 },
};

/* Linux GPIO number of GPIO<group>_<num>, or -1 if out of range. */
static inline int xm_gpio_to_linux(int group, int num)
{
	if (group < 0 || group >= XM_GPIO_GROUPS ||
	    num < 0 || num >= xm_gpio_groups[group].count)
		return -1;
	return xm_gpio_groups[group].linux_base + num;
}

/* Inverse of xm_gpio_to_linux(): 0 and the XM group/num, or -1. */
static inline int xm_gpio_from_linux(int gpio, int *group, int *num)
{
	int g;

	for (g = 0; g < XM_GPIO_GROUPS; g++) {
		int n = gpio - xm_gpio_groups[g].linux_base;

		if (n >= 0 && n < xm_gpio_groups[g].count) {
			*group = g;
			*num = n;
			return 0;
		}
	}
	return -1;
}

#endif /* XM_PINS_H */
