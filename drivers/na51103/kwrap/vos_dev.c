// SPDX-License-Identifier: GPL-2.0
/*
 * Character device numbers for the HDAL drivers. The first call allocates
 * a dynamic major; every region, from any module, then gets the next
 * minors of that major. Minors are not reused after release.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/fs.h>
#include <linux/kdev_t.h>
#include <linux/mutex.h>
#include <kwrap/dev.h>
#include "kwrap_internal.h"

static DEFINE_MUTEX(dev_lock);
static unsigned int dev_major;
static unsigned int dev_next_minor;

int vos_alloc_chrdev_region(dev_t *ret_dev, unsigned int count, const char *name)
{
	dev_t dev;
	int ret;

	if (!ret_dev || !count)
		return -EINVAL;

	mutex_lock(&dev_lock);
	if (!dev_major) {
		ret = alloc_chrdev_region(&dev, 0, count, name);
		if (!ret) {
			dev_major = MAJOR(dev);
			dev_next_minor = MINOR(dev) + count;
		}
	} else if (dev_next_minor + count > MINORMASK + 1) {
		ret = -ENOSPC;
	} else {
		dev = MKDEV(dev_major, dev_next_minor);
		ret = register_chrdev_region(dev, count, name);
		if (!ret)
			dev_next_minor += count;
	}
	mutex_unlock(&dev_lock);

	if (ret) {
		vos_err(rtos_dev_debug_level, "%s: %u minor(s) failed %d\n", name, count, ret);
		return ret;
	}
	*ret_dev = dev;
	vos_trace(rtos_dev_debug_level, "%s: %u:%u..%u\n", name, MAJOR(dev), MINOR(dev),
		  MINOR(dev) + count - 1);
	return 0;
}
EXPORT_SYMBOL(vos_alloc_chrdev_region);

void vos_unregister_chrdev_region(dev_t from, unsigned int count)
{
	if (!dev_major || MAJOR(from) != dev_major) {
		vos_err(rtos_dev_debug_level, "%u:%u was not allocated here\n", MAJOR(from), MINOR(from));
		return;
	}
	unregister_chrdev_region(from, count);
}
EXPORT_SYMBOL(vos_unregister_chrdev_region);

struct cdev *vos_icdev(const struct inode *inode)
{
	return inode->i_cdev;
}
EXPORT_SYMBOL(vos_icdev);

dev_t vos_irdev(const struct inode *inode)
{
	return inode->i_rdev;
}
EXPORT_SYMBOL(vos_irdev);
