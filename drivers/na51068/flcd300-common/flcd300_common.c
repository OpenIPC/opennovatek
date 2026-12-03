// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-common for NA51068: the vendor has no separate
 * flcd300-drv.ko here (its controller code is in flcd300-common.ko), so
 * this module holds both NA51103 parts: open_flcd300-common (the pixel
 * clock, /proc/flcd300) and open_flcd300-drv (the controller,
 * lcd300@fda00000), started in that order.
 *
 * The shared files end in module_init()/module_exit(); those expand to
 * nothing here and this file's init and exit call the functions.
 */
#include <linux/module.h>

/* one LCD310 here; its clock is "fda00000.lcd310", not the device name */
#define LCD310_CLK_NAMES	{ "fda00000.lcd310", "fda10000.lcd310" }
#define LCD310_CLK_NAME(pdev)	clk_name[0]

#undef module_init
#undef module_exit
#define module_init(fn)
#define module_exit(fn)
/* the first part's exit also undoes a failed start: not in .exit.text */
#undef __exit
#define __exit

#include "../../na51103/flcd300-common/flcd300_common.c"
#include "../../na51103/flcd300-drv/flcd300_drv.c"

static int __init flcd300_68_init(void)
{
	int ret = flcd300_common_init();

	if (ret)
		return ret;
	ret = lcd310_driver_init();
	if (ret)
		flcd300_common_exit();
	return ret;
}

static void __exit flcd300_68_exit(void)
{
	lcd310_driver_exit();
	flcd300_common_exit();
}

/* what module_init()/module_exit() make of a module's entry points */
int init_module(void) __attribute__((alias("flcd300_68_init")));
void cleanup_module(void) __attribute__((alias("flcd300_68_exit")));
