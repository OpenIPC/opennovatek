// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmGpioI2c: /dev/xm_gpioi2c and XmGpioI2cApi_*(), replacing the
 * vendor's XmGpioI2c.ko: an I2C master bit-banged on two pins requested
 * through open_XmGpio. See README.md.
 *
 * Locking: xm_gpioi2c_lock (mutex) protects the handle IDR and the
 * request counts; a transfer pins its bus with node->users and serialises
 * on node->bus_lock, so cancel waits for it.
 *
 * A bus is shared by every request for the same two pins (XmPse and
 * XmLT8612C both use GPIO2_8/GPIO2_9) and counted: it and its pins go
 * with the last cancel, so one user's cancel cannot pull the bus from
 * under another.
 */
#include <linux/atomic.h>
#include <linux/fs.h>
#include <linux/idr.h>
#include <linux/irqflags.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/wait_bit.h>

#include <xm/xm_common.h>
#include <xm/xm_compat.h>
#include <xm/xm_gpio.h>
#include <xm/xm_gpioi2c.h>

#include "xm_gpioi2c_bus.h"

struct xm_gpioi2c_node {
	u32 handle;
	struct xm_gpioi2c_request req;
	int fixed;
	unsigned int refs;		/* requests not yet cancelled */
	atomic_t users;
	struct mutex bus_lock;		/* one transfer at a time */
	struct xm_i2c_bus bus;
};

static DEFINE_MUTEX(xm_gpioi2c_lock);
static DEFINE_IDR(xm_gpioi2c_idr);

/* --- line access through open_XmGpio ----------------------------------- */

static void xm_gpioi2c_line(u32 handle, int high)
{
	/* open drain: input lets the pull-up win, output drives low */
	if (high)
		XmGpioApi_setDirection(handle, 0, 0);
	else
		XmGpioApi_setDirection(handle, 1, 0);
}

static void xm_gpioi2c_scl(void *ctx, int high)
{
	struct xm_gpioi2c_node *node = ctx;

	xm_gpioi2c_line(node->req.scl.handle, high);
}

static void xm_gpioi2c_sda(void *ctx, int high)
{
	struct xm_gpioi2c_node *node = ctx;

	xm_gpioi2c_line(node->req.sda.handle, high);
}

static int xm_gpioi2c_sda_get(void *ctx)
{
	struct xm_gpioi2c_node *node = ctx;

	return XmGpioApi_read(node->req.sda.handle) != 0;
}

static void xm_gpioi2c_delay(void *ctx, unsigned int us)
{
	XmComm_Time_delayUs(us);
}

static unsigned long xm_gpioi2c_byte_begin(void *ctx)
{
	unsigned long flags;

	local_irq_save(flags);
	return flags;
}

static void xm_gpioi2c_byte_end(void *ctx, unsigned long flags)
{
	local_irq_restore(flags);
}

static u64 xm_gpioi2c_now_ms(void *ctx)
{
	return XmComm_Time_getNowMs();
}

static void xm_gpioi2c_yield(void *ctx)
{
	cond_resched();
}

static const struct xm_i2c_bus_ops xm_gpioi2c_ops = {
	.scl		= xm_gpioi2c_scl,
	.sda		= xm_gpioi2c_sda,
	.sda_get	= xm_gpioi2c_sda_get,
	.delay_us	= xm_gpioi2c_delay,
	.byte_begin	= xm_gpioi2c_byte_begin,
	.byte_end	= xm_gpioi2c_byte_end,
	.now_ms		= xm_gpioi2c_now_ms,
	.yield		= xm_gpioi2c_yield,
};

/* --- handles ------------------------------------------------------------ */

/* handle: pointer-sized in the user ABI (xm_i2c_rw), ours fit in an int */
static struct xm_gpioi2c_node *xm_gpioi2c_get(unsigned long handle)
{
	struct xm_gpioi2c_node *node = NULL;

	if (!handle || handle > INT_MAX)
		return NULL;
	mutex_lock(&xm_gpioi2c_lock);
	node = idr_find(&xm_gpioi2c_idr, handle);
	if (node)
		atomic_inc(&node->users);
	mutex_unlock(&xm_gpioi2c_lock);
	return node;
}

static void xm_gpioi2c_put(struct xm_gpioi2c_node *node)
{
	if (atomic_dec_and_test(&node->users))
		wake_up_var(&node->users);
}

static bool xm_gpio_same_pin(const struct xm_gpio_request *a,
			     const struct xm_gpio_request *b)
{
	return a->group == b->group && a->num == b->num;
}

/* caller holds xm_gpioi2c_lock */
static struct xm_gpioi2c_node *
xm_gpioi2c_find_pins(const struct xm_gpioi2c_request *req)
{
	struct xm_gpioi2c_node *node;
	int id;

	idr_for_each_entry(&xm_gpioi2c_idr, node, id)
		if (xm_gpio_same_pin(&node->req.scl, &req->scl) &&
		    xm_gpio_same_pin(&node->req.sda, &req->sda))
			return node;
	return NULL;
}

/* caller holds xm_gpioi2c_lock; returns the first GPIO cancel error */
static int xm_gpioi2c_release(struct xm_gpioi2c_node *node)
{
	int ret, ret2;

	idr_remove(&xm_gpioi2c_idr, node->handle);
	wait_var_event(&node->users, !atomic_read(&node->users));

	ret = XmGpioApi_cancelRequest(node->req.scl.handle);
	if (ret)
		pr_err("xm_gpioi2c: releasing SCL GPIO%d_%d: %d\n",
		       node->req.scl.group, node->req.scl.num, ret);
	ret2 = XmGpioApi_cancelRequest(node->req.sda.handle);
	if (ret2)
		pr_err("xm_gpioi2c: releasing SDA GPIO%d_%d: %d\n",
		       node->req.sda.group, node->req.sda.num, ret2);
	mutex_destroy(&node->bus_lock);
	kfree(node);
	return ret ? ret : ret2;
}

int XmGpioI2cApi_request(struct xm_gpioi2c_request *req, int fixed)
{
	struct xm_gpioi2c_node *node;
	int ret, id;

	if (!req)
		return -EINVAL;

	mutex_lock(&xm_gpioi2c_lock);
	node = xm_gpioi2c_find_pins(req);
	if (node) {
		node->refs++;
		req->handle = node->handle;
		req->scl.handle = node->req.scl.handle;
		req->sda.handle = node->req.sda.handle;
		ret = 0;
		goto out;
	}

	ret = XmGpioApi_request(&req->scl, fixed);
	if (ret) {
		pr_err("xm_gpioi2c: request SCL GPIO%d_%d failed: %d\n",
		       req->scl.group, req->scl.num, ret);
		goto out;
	}
	ret = XmGpioApi_request(&req->sda, fixed);
	if (ret) {
		pr_err("xm_gpioi2c: request SDA GPIO%d_%d failed: %d\n",
		       req->sda.group, req->sda.num, ret);
		goto err_scl;
	}

	node = kzalloc(sizeof(*node), GFP_KERNEL);
	if (!node) {
		ret = -ENOMEM;
		goto err_sda;
	}
	id = idr_alloc_cyclic(&xm_gpioi2c_idr, node, 1, INT_MAX, GFP_KERNEL);
	if (id < 0) {
		ret = id;
		kfree(node);
		goto err_sda;
	}
	node->handle = id;
	req->handle = id;
	node->req = *req;
	node->fixed = fixed;
	node->refs = 1;
	mutex_init(&node->bus_lock);
	node->bus.ops = &xm_gpioi2c_ops;
	node->bus.ctx = node;
	node->bus.fast = req->speed != XM_GPIOI2C_SPEED_STANDARD;
	goto out;

err_sda:
	XmGpioApi_cancelRequest(req->sda.handle);
err_scl:
	XmGpioApi_cancelRequest(req->scl.handle);
out:
	mutex_unlock(&xm_gpioi2c_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(XmGpioI2cApi_request);

int XmGpioI2cApi_cancelRequest(unsigned long handle)
{
	struct xm_gpioi2c_node *node = NULL;
	int ret = -ENOENT;

	mutex_lock(&xm_gpioi2c_lock);
	if (handle && handle <= INT_MAX)
		node = idr_find(&xm_gpioi2c_idr, handle);
	if (node)
		ret = --node->refs ? 0 : xm_gpioi2c_release(node);
	mutex_unlock(&xm_gpioi2c_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(XmGpioI2cApi_cancelRequest);

/*
 * Every message is sent, as the vendor does; -EIO if any byte was not
 * acknowledged (a missing or busy chip), so callers can tell.
 */
static int xm_gpioi2c_xfer(struct xm_i2c_rw *rw, bool read)
{
	struct xm_gpioi2c_node *node;
	int ret = 0;
	u32 i;

	if (!rw || (rw->count && !rw->msgs))
		return -EINVAL;
	for (i = 0; i < rw->count; i++)
		if (rw->msgs[i].len && !rw->msgs[i].data)
			return -EINVAL;
	node = xm_gpioi2c_get(rw->handle);
	if (!node)
		return -ENOENT;

	mutex_lock(&node->bus_lock);
	for (i = 0; i < rw->count; i++) {
		const struct xm_i2c_msg *msg = &rw->msgs[i];
		int nacks;

		nacks = read ? xm_i2c_bus_read_msg(&node->bus, msg) :
			       xm_i2c_bus_write_msg(&node->bus, msg);
		if (nacks) {
			pr_warn_ratelimited("xm_gpioi2c: %s 0x%02x reg 0x%x: %d byte(s) not acknowledged\n",
					    read ? "read" : "write",
					    msg->dev_addr & 0xff, msg->reg_addr,
					    nacks);
			ret = -EIO;
		}
	}
	mutex_unlock(&node->bus_lock);
	xm_gpioi2c_put(node);
	return ret;
}

int XmGpioI2cApi_write(struct xm_i2c_rw *rw)
{
	return xm_gpioi2c_xfer(rw, false);
}
EXPORT_SYMBOL_GPL(XmGpioI2cApi_write);

int XmGpioI2cApi_read(struct xm_i2c_rw *rw)
{
	return xm_gpioi2c_xfer(rw, true);
}
EXPORT_SYMBOL_GPL(XmGpioI2cApi_read);

/*
 * /dev/xm_gpioi2c keeps the vendor's answer to a NACK: success, with
 * whatever was clocked in (user space probes chips that way).
 */
static int xm_gpioi2c_ioctl_write(struct xm_i2c_rw *rw)
{
	int ret = XmGpioI2cApi_write(rw);

	return ret == -EIO ? 0 : ret;
}

static int xm_gpioi2c_ioctl_read(struct xm_i2c_rw *rw)
{
	int ret = XmGpioI2cApi_read(rw);

	return ret == -EIO ? 0 : ret;
}

int XmGpioI2cApi_pollACK(u32 handle, u8 dev_addr, u32 timeout_ms)
{
	struct xm_gpioi2c_node *node = xm_gpioi2c_get(handle);
	int ret;

	if (!node)
		return -ENOENT;
	mutex_lock(&node->bus_lock);
	ret = xm_i2c_bus_poll_ack(&node->bus, dev_addr, timeout_ms);
	mutex_unlock(&node->bus_lock);
	xm_gpioi2c_put(node);
	if (ret)
		pr_warn("xm_gpioi2c: no ACK from 0x%02x within %u ms\n",
			dev_addr, timeout_ms);
	return ret;
}
EXPORT_SYMBOL_GPL(XmGpioI2cApi_pollACK);

int XmGpioI2cApi_init(void)
{
	return 0;
}
EXPORT_SYMBOL_GPL(XmGpioI2cApi_init);

int XmGpioI2cApi_destroy(void)
{
	struct xm_gpioi2c_node *node;
	int id;

	mutex_lock(&xm_gpioi2c_lock);
	idr_for_each_entry(&xm_gpioi2c_idr, node, id)
		xm_gpioi2c_release(node);
	mutex_unlock(&xm_gpioi2c_lock);
	return 0;
}
EXPORT_SYMBOL_GPL(XmGpioI2cApi_destroy);

static long xm_gpioi2c_ioctl(struct file *file, unsigned int cmd,
			     unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct xm_gpioi2c_request req;
	unsigned long handle;
	int ret;

	switch (cmd) {
	case XM_GPIOI2C_REQUEST:
		if (copy_from_user(&req, uarg, sizeof(req)))
			return -EFAULT;
		ret = XmGpioI2cApi_request(&req, 0);
		if (ret)
			return ret;
		if (copy_to_user(uarg, &req, sizeof(req))) {
			/* the caller never saw the handle: drop what the request took */
			XmGpioI2cApi_cancelRequest(req.handle);
			return -EFAULT;
		}
		return 0;

	case XM_GPIOI2C_CANCEL_REQUEST:
		if (copy_from_user(&handle, uarg, sizeof(handle)))
			return -EFAULT;
		return XmGpioI2cApi_cancelRequest(handle);

	case XM_GPIOI2C_READ:
		return XmComm_I2C_processReadWrite(uarg, xm_gpioi2c_ioctl_read, 1);

	case XM_GPIOI2C_WRITE:
		return XmComm_I2C_processReadWrite(uarg, xm_gpioi2c_ioctl_write, 0);
	}
	return -ENOTTY;
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller: the AArch32 numbers and layouts. READ / WRITE go to
 * XmComm_I2C_processReadWrite(), which reads the AArch32 xm_i2c_rw /
 * xm_i2c_msg of a compat task itself.
 */
static long xm_gpioi2c_compat_ioctl(struct file *file, unsigned int cmd,
				    unsigned long arg)
{
	void __user *uarg = compat_ptr(arg);
	struct xm_gpioi2c_request32 req32;
	struct xm_gpioi2c_request req;
	u32 handle;
	int ret;

	switch (cmd) {
	case XM_IOC32(XM_GPIOI2C_REQUEST, struct xm_gpioi2c_request32):
		if (copy_from_user(&req32, uarg, sizeof(req32)))
			return -EFAULT;
		xm_gpioi2c_request_from32(&req, &req32);
		ret = XmGpioI2cApi_request(&req, 0);
		if (ret)
			return ret;
		xm_gpioi2c_request_to32(&req32, &req);
		if (copy_to_user(uarg, &req32, sizeof(req32))) {
			XmGpioI2cApi_cancelRequest(req.handle);
			return -EFAULT;
		}
		return 0;

	case XM_IOC32(XM_GPIOI2C_CANCEL_REQUEST, u32):
		if (copy_from_user(&handle, uarg, sizeof(handle)))
			return -EFAULT;
		return XmGpioI2cApi_cancelRequest(handle);

	case XM_IOC32(XM_GPIOI2C_READ, struct xm_i2c_rw32):
		return XmComm_I2C_processReadWrite(uarg, xm_gpioi2c_ioctl_read, 1);

	case XM_IOC32(XM_GPIOI2C_WRITE, struct xm_i2c_rw32):
		return XmComm_I2C_processReadWrite(uarg, xm_gpioi2c_ioctl_write, 0);
	}
	return -ENOTTY;
}

NVT_COMPAT_SIZE(struct xm_gpioi2c_request32, 0x48);
static_assert(XM_IOC32(XM_GPIOI2C_REQUEST, struct xm_gpioi2c_request32) == 0xc0484901);
static_assert(XM_IOC32(XM_GPIOI2C_CANCEL_REQUEST, u32) == 0x40044902);
static_assert(XM_IOC32(XM_GPIOI2C_READ, struct xm_i2c_rw32) == 0xc00c4903);
static_assert(XM_IOC32(XM_GPIOI2C_WRITE, struct xm_i2c_rw32) == 0x400c4904);
#endif

static const struct file_operations xm_gpioi2c_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= xm_gpioi2c_ioctl,
	NVT_COMPAT_IOCTL(xm_gpioi2c_compat_ioctl)
	.llseek		= noop_llseek,
};

static struct miscdevice xm_gpioi2c_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= XM_GPIOI2C_DEV_NAME,
	.fops	= &xm_gpioi2c_fops,
};

static int __init xm_gpioi2c_init(void)
{
	return misc_register(&xm_gpioi2c_misc);
}

static void __exit xm_gpioi2c_exit(void)
{
	misc_deregister(&xm_gpioi2c_misc);
	XmGpioI2cApi_destroy();
	idr_destroy(&xm_gpioi2c_idr);
}

module_init(xm_gpioi2c_init);
module_exit(xm_gpioi2c_exit);

MODULE_DESCRIPTION("Xiongmai GPIO bit-banged I2C for NA51103 (open XmGpioI2c)");
MODULE_LICENSE("GPL");
