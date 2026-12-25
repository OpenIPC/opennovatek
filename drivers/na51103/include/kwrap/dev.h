/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Character device numbers for HDAL drivers. All regions handed out by
 * vos_alloc_chrdev_region() share one dynamically allocated major; minors
 * are given out consecutively in call order.
 */
#ifndef _VOS_CDEV_H_
#define _VOS_CDEV_H_

#if defined(__KERNEL__)
#include <linux/cdev.h>
#include <linux/fs.h>

/* 0 on success, negative on failure */
int vos_alloc_chrdev_region(dev_t *ret_dev, unsigned int count, const char *name);
void vos_unregister_chrdev_region(dev_t from, unsigned int count);
struct cdev *vos_icdev(const struct inode *inode);
dev_t vos_irdev(const struct inode *inode);
#endif

#endif /* _VOS_CDEV_H_ */
