// SPDX-License-Identifier: GPL-2.0
/*
 * open_drvdummy: the NT9832x SDK's "dummy sample driver". Three copies ship
 * on the boards (vos/dummy, hdal/dummy, hdal/comm/dummy, all drvdummy.ko);
 * they are build templates that do nothing when loaded (the vos one prints
 * the size of a kwrap spinlock) and no board script loads them. This one
 * stands in for all three: it loads and unloads, nothing else.
 */
#include <linux/kernel.h>
#include <linux/module.h>

static int __init drvdummy_init(void)
{
	return 0;
}

static void __exit drvdummy_exit(void)
{
}

module_init(drvdummy_init);
module_exit(drvdummy_exit);

MODULE_DESCRIPTION("dummy sample driver (open)");
MODULE_LICENSE("GPL");
