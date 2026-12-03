// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd200-pip for NA51068: the vendor's flcd200-pip.ko here also
 * holds the controller (there is no flcd200-drv.ko), so this module is
 * NA51103's open_flcd200-drv (the controller, lcd200@fdb00000) and
 * open_flcd200-pip, started in that order.
 *
 * The shared files end in module_init()/module_exit(); those expand to
 * nothing here and this file's init and exit call the functions.
 */
#include <linux/module.h>

#define LCD200_CLK_NAME		"fdb00000.lcd210"
/* NA51068's pip_post_init() / pip_post_cleanup() switch the CVBS DAC */
#define LCD200_CVBS_DAC_AT_INIT

#undef module_init
#undef module_exit
#define module_init(fn)
#define module_exit(fn)
/* the first part's exit also undoes a failed start: not in .exit.text */
#undef __exit
#define __exit

#include "../../na51103/flcd200-drv/lcd200_drv.c"
#include "../../na51103/flcd200-pip/lcd200_pip.c"

/* NA51068's flcd200-pip.ko has one more parameter: accepted */
static int bootlogo_state;
module_param(bootlogo_state, int, 0444);
MODULE_PARM_DESC(bootlogo_state, "accepted (the boot logo stays until SET_MP_INIT)");

static int __init flcd200_68_init(void)
{
	int ret = lcd200_init();

	if (ret)
		return ret;
	ret = pip_init();
	if (ret)
		lcd200_exit();
	return ret;
}

static void __exit flcd200_68_exit(void)
{
	pip_exit();
	lcd200_exit();
}

/* what module_init()/module_exit() make of a module's entry points */
int init_module(void) __attribute__((alias("flcd200_68_init")));
void cleanup_module(void) __attribute__((alias("flcd200_68_exit")));
