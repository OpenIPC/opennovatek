// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for the XM GPIO numbering (include/xm/xm_pins.h) shared by
 * open_XmGpio and open_XmDemux. The user-ABI headers of the GPIO, GPIO-I2C,
 * EEPROM and ES8310 devices are included for their NVT_ABI layout pins: an
 * x86-64 host checks the AArch64 sizes, offsets and ioctl numbers.
 */
#include "host.h"
#include <xm/xm_pins.h>
#include <xm/xm_gpio.h>
#include <xm/xm_gpioi2c.h>
#include <xm/xm_e2prom.h>
#include <xm/xm_es8310.h>

int main(void)
{
	int g, n, gpio, total = 0;

	/* the group order and Linux bases of plat/nvt-gpio.h (C_GPIO()...) */
	CHECK_EQ(xm_gpio_to_linux(0, 0), 0x00);	/* C */
	CHECK_EQ(xm_gpio_to_linux(1, 0), 0x20);	/* J */
	CHECK_EQ(xm_gpio_to_linux(2, 0), 0x40);	/* P */
	CHECK_EQ(xm_gpio_to_linux(3, 0), 0x60);	/* E */
	CHECK_EQ(xm_gpio_to_linux(4, 0), 0x80);	/* D */
	CHECK_EQ(xm_gpio_to_linux(5, 0), 0xa0);	/* S */

	/* rcS: "XmGpio setlow 3 15" is E_GPIO15 */
	CHECK_EQ(xm_gpio_to_linux(3, 15), 111);
	CHECK_EQ(xm_gpio_to_linux(5, 35), 0xa0 + 35);

	/* ranges */
	CHECK_EQ(xm_gpio_to_linux(0, 8), -1);
	CHECK_EQ(xm_gpio_to_linux(1, 5), -1);
	CHECK_EQ(xm_gpio_to_linux(2, 32), -1);
	CHECK_EQ(xm_gpio_to_linux(3, 16), -1);
	CHECK_EQ(xm_gpio_to_linux(4, 10), -1);
	CHECK_EQ(xm_gpio_to_linux(5, 36), -1);
	CHECK_EQ(xm_gpio_to_linux(6, 0), -1);
	CHECK_EQ(xm_gpio_to_linux(-1, 0), -1);
	CHECK_EQ(xm_gpio_to_linux(0, -1), -1);

	/* round trip over every pin, no overlaps */
	for (g = 0; g < XM_GPIO_GROUPS; g++) {
		for (n = 0; n < xm_gpio_groups[g].count; n++) {
			int g2 = -1, n2 = -1;

			gpio = xm_gpio_to_linux(g, n);
			CHECK(gpio >= 0);
			CHECK_EQ(xm_gpio_from_linux(gpio, &g2, &n2), 0);
			CHECK_EQ(g2, g);
			CHECK_EQ(n2, n);
			total++;
		}
	}
	CHECK_EQ(total, 107);
	CHECK_EQ(xm_gpio_from_linux(8, &g, &n), -1);	/* C has 8 pins */
	CHECK_EQ(xm_gpio_from_linux(0xa0 + 36, &g, &n), -1);

	TEST_DONE();
}
