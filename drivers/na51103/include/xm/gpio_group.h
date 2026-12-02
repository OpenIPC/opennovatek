/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Xiongmai module parameters name NA51103 pins as "group,num" pairs. The
 * groups are the SoC's GPIO banks, in the order the vendor modules number
 * them; the Linux GPIO number is the bank base plus the pin (the same
 * numbering as include/dt-bindings/gpio/nvt-na51103-gpio.h).
 */
#ifndef XM_GPIO_GROUP_H
#define XM_GPIO_GROUP_H

#define XM_GPIO_NGROUPS	6

/* Linux GPIO number of pin <num> of bank <group>, or -1 if out of range. */
static inline int xm_gpio_group_pin(int group, int num)
{
	static const struct {
		char name;
		unsigned char base;
		unsigned char count;
	} banks[XM_GPIO_NGROUPS] = {
		{ 'C', 0x00, 8 },	/* 0: C_GPIO */
		{ 'J', 0x20, 5 },	/* 1: J_GPIO */
		{ 'P', 0x40, 32 },	/* 2: P_GPIO */
		{ 'E', 0x60, 16 },	/* 3: E_GPIO */
		{ 'D', 0x80, 10 },	/* 4: D_GPIO */
		{ 'S', 0xa0, 36 },	/* 5: S_GPIO */
	};

	if (group < 0 || group >= XM_GPIO_NGROUPS ||
	    num < 0 || num >= banks[group].count)
		return -1;
	return banks[group].base + num;
}

#endif
