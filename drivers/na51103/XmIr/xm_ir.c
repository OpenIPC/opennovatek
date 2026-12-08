// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmIr: /dev/Hi_IR, the infrared remote's key device of Xiongmai's
 * 4.19 kernel (built into its nvt_ir driver, "xm_ir"), which OpenIPC's
 * kernel does not have. See README.md.
 *
 * The App's key thread (libXmDvr KeyPad_task) opens /dev/Hi_IR
 * (O_RDONLY | O_NONBLOCK), waits up to 100 ms in select() for a 12-byte
 * key record, then scans the front-panel key matrix through /dev/xm_gpio
 * and sleeps 10 ms. Without the device it skips the select(): the scan
 * runs about every 20 ms instead of every 130 ms, six to seven times the
 * vendor's GPIO ioctls, all through the App's start-up.
 *
 * This module gives the device and its interface (one opener, poll,
 * 12-byte records) without the remote controller's decoder: no key is
 * ever reported, as on a board whose remote is not pressed.
 */
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/poll.h>
#include <linux/sched.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#define XM_IR_RECORD	12	/* bytes a key record has (the App reads 12) */
#define XM_IR_QUEUE	16

static DECLARE_WAIT_QUEUE_HEAD(xm_ir_wait);
static DEFINE_SPINLOCK(xm_ir_lock);
static u8 xm_ir_q[XM_IR_QUEUE][XM_IR_RECORD];
static unsigned int xm_ir_head, xm_ir_count;
static atomic_t xm_ir_open_count = ATOMIC_INIT(0);

/* one record out of the queue into rec; false if it is empty */
static bool xm_ir_take(u8 *rec)
{
	unsigned long flags;
	bool got = false;

	spin_lock_irqsave(&xm_ir_lock, flags);
	if (xm_ir_count) {
		memcpy(rec, xm_ir_q[xm_ir_head], XM_IR_RECORD);
		xm_ir_head = (xm_ir_head + 1) % XM_IR_QUEUE;
		xm_ir_count--;
		got = true;
	}
	spin_unlock_irqrestore(&xm_ir_lock, flags);
	return got;
}

static int xm_ir_open(struct inode *inode, struct file *file)
{
	/* the vendor's: "Error: device already open." */
	if (atomic_cmpxchg(&xm_ir_open_count, 0, 1)) {
		pr_err("xm_ir: Error: device already open.\n");
		return -EBUSY;
	}
	return 0;
}

static int xm_ir_release(struct inode *inode, struct file *file)
{
	atomic_set(&xm_ir_open_count, 0);
	return 0;
}

static ssize_t xm_ir_read(struct file *file, char __user *buf, size_t len, loff_t *pos)
{
	u8 rec[XM_IR_RECORD];
	int ret;

	if (len < XM_IR_RECORD)
		return -EINVAL;
	while (!xm_ir_take(rec)) {
		if (file->f_flags & O_NONBLOCK)
			return -EAGAIN;
		ret = wait_event_interruptible(xm_ir_wait, READ_ONCE(xm_ir_count));
		if (ret)
			return ret;
	}
	if (copy_to_user(buf, rec, XM_IR_RECORD))
		return -EFAULT;
	return XM_IR_RECORD;
}

static __poll_t xm_ir_poll(struct file *file, poll_table *wait)
{
	poll_wait(file, &xm_ir_wait, wait);
	return READ_ONCE(xm_ir_count) ? EPOLLIN | EPOLLRDNORM : 0;
}

static const struct file_operations xm_ir_fops = {
	.owner = THIS_MODULE,
	.open = xm_ir_open,
	.release = xm_ir_release,
	.read = xm_ir_read,
	.poll = xm_ir_poll,
	.llseek = noop_llseek,
};

static struct miscdevice xm_ir_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "Hi_IR",
	.fops = &xm_ir_fops,
};

static int __init xm_ir_init(void)
{
	return misc_register(&xm_ir_misc);
}

static void __exit xm_ir_exit(void)
{
	misc_deregister(&xm_ir_misc);
}

module_init(xm_ir_init);
module_exit(xm_ir_exit);
MODULE_DESCRIPTION("/dev/Hi_IR, the IR remote key device of Xiongmai's kernel, without a decoder (NA51103)");
MODULE_LICENSE("GPL");
