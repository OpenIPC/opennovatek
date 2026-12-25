// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmGpio: /dev/xm_gpio and XmGpioApi_*(), replacing the vendor's
 * XmGpio.ko. Pins are claimed through gpiolib (gpio-nvt, one chip at base
 * 0) after XmDemux has put them in GPIO mode. See README.md.
 *
 * Locking: xm_gpio_lock (mutex) serialises request/cancel/clear. Handle
 * lookups for the pin operations take only xm_gpio_idr_lock (spinlock)
 * and pin the node with node->users, so those operations work in atomic
 * context (open_XmGpioI2c clocks bytes with interrupts off); cancel waits
 * for users to drop to zero before freeing.
 */
#include <linux/atomic.h>
#include <linux/build_bug.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/idr.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/wait_bit.h>

#include <plat/nvt-gpio.h>

#include <xm/xm_compat.h>
#include <xm/xm_demux.h>
#include <xm/xm_gpio.h>
#include <xm/xm_pins.h>

#define XM_GPIO_DEFAULT_DEMUX_OWNER	"XmGpio_Demux"

struct xm_gpio_node {
	u32 handle;
	struct xm_gpio_request req;	/* owner NUL-terminated */
	struct xm_demux_request demux;	/* what was given to XmDemuxApi_request() */
	struct gpio_desc *desc;
	int gpio;
	int fixed;
	atomic_t users;			/* operations in progress */
	int tgid;
	int pid;
	char comm[TASK_COMM_LEN];
	char label[XM_GPIO_OWNER_LEN];	/* gpiolib keeps a pointer to it */
};

static DEFINE_MUTEX(xm_gpio_lock);
static DEFINE_SPINLOCK(xm_gpio_idr_lock);
static DEFINE_IDR(xm_gpio_idr);

static struct xm_gpio_node *xm_gpio_get(u32 handle)
{
	struct xm_gpio_node *node;
	unsigned long flags;

	if (!handle || handle > INT_MAX)
		return NULL;
	spin_lock_irqsave(&xm_gpio_idr_lock, flags);
	node = idr_find(&xm_gpio_idr, handle);
	if (node)
		atomic_inc(&node->users);
	spin_unlock_irqrestore(&xm_gpio_idr_lock, flags);
	return node;
}

static void xm_gpio_put(struct xm_gpio_node *node)
{
	if (atomic_dec_and_test(&node->users))
		wake_up_var(&node->users);
}

static void xm_gpio_print_node(const char *who, const struct xm_gpio_node *n)
{
	pr_info("@%s->GpioRequestNode_print, GPIO%d_%d, process:%s, tgid:%d, pid:%d, aOwnerName:%s, DemuxCtrlMask: 0x%X, handle: 0x%X.\n",
		who, n->req.group, n->req.num, n->comm, n->tgid, n->pid,
		n->req.owner, n->req.demux_ctrl, n->handle);
}

/* caller holds xm_gpio_lock */
static struct xm_gpio_node *xm_gpio_find_pin(int gpio)
{
	struct xm_gpio_node *node;
	int id;

	idr_for_each_entry(&xm_gpio_idr, node, id)
		if (node->gpio == gpio)
			return node;
	return NULL;
}

static void xm_gpio_fill_demux(struct xm_demux_request *dreq,
			       const struct xm_gpio_request *req)
{
	memset(dreq, 0, sizeof(*dreq));
	snprintf(dreq->func_name, sizeof(dreq->func_name), "GPIO%d_%d",
		 req->group, req->num);
	strscpy(dreq->owner,
		req->owner[0] ? req->owner : XM_GPIO_DEFAULT_DEMUX_OWNER,
		sizeof(dreq->owner));
	dreq->ctrl_mask = req->demux_ctrl;
}

/* caller holds xm_gpio_lock; node is still in the IDR */
static void xm_gpio_release(struct xm_gpio_node *node)
{
	unsigned long flags;

	spin_lock_irqsave(&xm_gpio_idr_lock, flags);
	idr_remove(&xm_gpio_idr, node->handle);
	spin_unlock_irqrestore(&xm_gpio_idr_lock, flags);

	wait_var_event(&node->users, !atomic_read(&node->users));
	gpio_free(node->gpio);
	/* the demux record may already be gone (XM_DEMUX_CLEAR) */
	XmDemuxApi_cancelRequest(&node->demux);
	kfree(node);
}

static int xm_gpio_do_request(struct xm_gpio_request *req, int fixed,
			      bool *created)
{
	struct xm_demux_request dreq;
	struct xm_gpio_node *node;
	unsigned long flags;
	int gpio, ret, id;

	*created = false;
	req->owner[sizeof(req->owner) - 1] = '\0';
	gpio = xm_gpio_to_linux(req->group, req->num);
	if (gpio < 0) {
		pr_err("xm_gpio: invalid pin GPIO%d_%d\n", req->group, req->num);
		return -EINVAL;
	}
	xm_gpio_fill_demux(&dreq, req);

	mutex_lock(&xm_gpio_lock);
	node = xm_gpio_find_pin(gpio);
	if (node) {
		if (strcasecmp(node->req.owner, req->owner)) {
			pr_warn("xm_gpio: GPIO%d_%d busy, owner %s, requested by %s\n",
				req->group, req->num, node->req.owner,
				req->owner);
			ret = -EBUSY;
			goto out;
		}
		/* same owner: re-apply the pads, hand back the same handle */
		ret = XmDemuxApi_request(&dreq, fixed);
		if (!ret)
			req->handle = node->handle;
		goto out;
	}

	ret = XmDemuxApi_request(&dreq, fixed);
	if (ret) {
		pr_err("xm_gpio: demux of GPIO%d_%d failed: %d\n",
		       req->group, req->num, ret);
		goto out;
	}

	node = kzalloc(sizeof(*node), GFP_KERNEL);
	if (!node) {
		ret = -ENOMEM;
		goto err_demux;
	}
	node->req = *req;
	node->demux = dreq;
	node->gpio = gpio;
	node->fixed = fixed;
	node->tgid = task_tgid_nr(current);
	node->pid = task_pid_nr(current);
	get_task_comm(node->comm, current);
	strscpy(node->label, req->owner[0] ? req->owner : "xm_gpio",
		sizeof(node->label));

	ret = gpio_request(gpio, node->label);
	if (ret) {
		pr_err("xm_gpio: gpio_request(%d) for GPIO%d_%d failed: %d\n",
		       gpio, req->group, req->num, ret);
		goto err_free;
	}
	node->desc = gpio_to_desc(gpio);

	idr_preload(GFP_KERNEL);
	spin_lock_irqsave(&xm_gpio_idr_lock, flags);
	id = idr_alloc_cyclic(&xm_gpio_idr, node, 1, INT_MAX, GFP_NOWAIT);
	if (id > 0)
		node->handle = id;
	spin_unlock_irqrestore(&xm_gpio_idr_lock, flags);
	idr_preload_end();
	if (id < 0) {
		ret = id;
		goto err_gpio;
	}

	node->req.handle = node->handle;
	req->handle = node->handle;
	*created = true;
	mutex_unlock(&xm_gpio_lock);
	return 0;

err_gpio:
	gpio_free(gpio);
err_free:
	kfree(node);
err_demux:
	XmDemuxApi_cancelRequest(&dreq);
out:
	mutex_unlock(&xm_gpio_lock);
	return ret;
}

int XmGpioApi_request(struct xm_gpio_request *req, int fixed)
{
	bool created;

	if (!req)
		return -EINVAL;
	return xm_gpio_do_request(req, fixed, &created);
}
EXPORT_SYMBOL_GPL(XmGpioApi_request);

int XmGpioApi_cancelRequest(u32 handle)
{
	struct xm_gpio_node *node = NULL;

	mutex_lock(&xm_gpio_lock);
	if (handle && handle <= INT_MAX)
		node = idr_find(&xm_gpio_idr, handle);
	if (node)
		xm_gpio_release(node);
	mutex_unlock(&xm_gpio_lock);

	if (!node) {
		pr_warn("xm_gpio: cancel: no request with handle 0x%X\n", handle);
		return -ENOENT;
	}
	return 0;
}
EXPORT_SYMBOL_GPL(XmGpioApi_cancelRequest);

int XmGpioApi_setDirection(u32 handle, int output, u32 value)
{
	struct xm_gpio_node *node = xm_gpio_get(handle);
	int ret;

	if (!node)
		return -ENOENT;
	if (output)
		ret = gpiod_direction_output_raw(node->desc, !!value);
	else
		ret = gpiod_direction_input(node->desc);
	xm_gpio_put(node);
	return ret;
}
EXPORT_SYMBOL_GPL(XmGpioApi_setDirection);

static int xm_gpio_is_output(struct xm_gpio_node *node)
{
	int dir = gpiod_get_direction(node->desc);

	if (dir < 0)
		return dir;
	return dir == GPIO_LINE_DIRECTION_OUT;
}

int XmGpioApi_getDirection(u32 handle)
{
	struct xm_gpio_node *node = xm_gpio_get(handle);
	int ret;

	if (!node)
		return -ENOENT;
	ret = xm_gpio_is_output(node);
	xm_gpio_put(node);
	return ret;
}
EXPORT_SYMBOL_GPL(XmGpioApi_getDirection);

int XmGpioApi_write(u32 handle, u32 value)
{
	struct xm_gpio_node *node = xm_gpio_get(handle);
	int ret;

	if (!node)
		return -ENOENT;
	ret = xm_gpio_is_output(node);
	if (ret == 1) {
		gpiod_set_raw_value(node->desc, !!value);
		ret = 0;
	} else if (ret == 0) {
		pr_warn_ratelimited("xm_gpio: write to input GPIO%d_%d\n",
				    node->req.group, node->req.num);
		ret = -EPERM;
	}
	xm_gpio_put(node);
	return ret;
}
EXPORT_SYMBOL_GPL(XmGpioApi_write);

int XmGpioApi_read(u32 handle)
{
	struct xm_gpio_node *node = xm_gpio_get(handle);
	int ret;

	if (!node)
		return -ENOENT;
	ret = gpiod_get_raw_value(node->desc);
	xm_gpio_put(node);
	return ret < 0 ? ret : !!ret;
}
EXPORT_SYMBOL_GPL(XmGpioApi_read);

int XmGpioApi_readGroup(u32 handle)
{
	pr_debug("xm_gpio: readGroup not supported with gpiolib\n");
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL_GPL(XmGpioApi_readGroup);

int XmGpioApi_writeGroup(u32 handle, u32 value)
{
	pr_debug("xm_gpio: writeGroup not supported with gpiolib\n");
	return -EOPNOTSUPP;
}
EXPORT_SYMBOL_GPL(XmGpioApi_writeGroup);

static int xm_gpio_set_once(const char *owner, int group, int num,
			    u32 demux_ctrl, int level)
{
	struct xm_gpio_request req = {
		.group = group,
		.num = num,
		.demux_ctrl = demux_ctrl,
	};
	bool created;
	int ret;

	if (owner)
		strscpy(req.owner, owner, sizeof(req.owner));
	ret = xm_gpio_do_request(&req, 1, &created);
	if (ret) {
		pr_err("xm_gpio: %s: cannot set GPIO%d_%d %s: %d\n",
		       req.owner, group, num, level ? "high" : "low", ret);
		return ret;
	}
	ret = XmGpioApi_setDirection(req.handle, 1, level);
	if (!ret)
		ret = XmGpioApi_write(req.handle, level);
	if (created)
		XmGpioApi_cancelRequest(req.handle);
	return ret;
}

int XmGpioApi_setHigh(const char *owner, int group, int num, u32 demux_ctrl)
{
	return xm_gpio_set_once(owner, group, num, demux_ctrl, 1);
}
EXPORT_SYMBOL_GPL(XmGpioApi_setHigh);

int XmGpioApi_setLow(const char *owner, int group, int num, u32 demux_ctrl)
{
	return xm_gpio_set_once(owner, group, num, demux_ctrl, 0);
}
EXPORT_SYMBOL_GPL(XmGpioApi_setLow);

static void xm_gpio_drop(bool only_user)
{
	struct xm_gpio_node *node;
	int id;

	mutex_lock(&xm_gpio_lock);
	idr_for_each_entry(&xm_gpio_idr, node, id) {
		if (only_user && node->fixed)
			continue;
		xm_gpio_release(node);
	}
	mutex_unlock(&xm_gpio_lock);
}

static void xm_gpio_print(void)
{
	struct xm_gpio_node *node;
	int id;

	mutex_lock(&xm_gpio_lock);
	idr_for_each_entry(&xm_gpio_idr, node, id)
		xm_gpio_print_node("GpioRequestMgr_print()", node);
	mutex_unlock(&xm_gpio_lock);
}

int XmGpioApi_init(void)
{
	return 0;
}
EXPORT_SYMBOL_GPL(XmGpioApi_init);

int XmGpioApi_destroy(void)
{
	xm_gpio_drop(false);
	return 0;
}
EXPORT_SYMBOL_GPL(XmGpioApi_destroy);

/* a user handle (pointer-sized, see xm_gpio.h) as the in-kernel u32 one */
static u32 xm_gpio_user_handle(unsigned long handle)
{
	return handle <= U32_MAX ? handle : 0;	/* 0 is never allocated */
}

/*
 * The ioctls on kernel copies, shared by the native and the compat entry
 * (which differ only in the layouts of the arguments, not in _IOC_NR).
 */

/* XM_GPIO_REQUEST: *req in, written back by the caller on success */
static int xm_gpio_ioc_request(struct xm_gpio_request *req, bool *created)
{
	return xm_gpio_do_request(req, 0, created);
}

/* the handle/value ioctls (nr 3..8); *out: val->value is to be copied back */
static int xm_gpio_ioc_value(unsigned int nr, struct xm_gpio_value *val,
			     bool *out)
{
	u32 handle = xm_gpio_user_handle(val->handle);
	int ret;

	*out = false;
	switch (nr) {
	case _IOC_NR(XM_GPIO_DIRECTION_SET):
		return XmGpioApi_setDirection(handle, val->value & 0xff,
					      (val->value >> 8) & 0xff);
	case _IOC_NR(XM_GPIO_WRITE):
		return XmGpioApi_write(handle, val->value);
	case _IOC_NR(XM_GPIO_GROUP_WRITE):
		return XmGpioApi_writeGroup(handle, val->value);
	case _IOC_NR(XM_GPIO_DIRECTION_GET):
		ret = XmGpioApi_getDirection(handle);
		break;
	case _IOC_NR(XM_GPIO_READ):
		ret = XmGpioApi_read(handle);
		break;
	default: /* XM_GPIO_GROUP_READ */
		ret = XmGpioApi_readGroup(handle);
		break;
	}
	if (ret < 0)
		return ret;
	val->value = ret;
	*out = true;
	return 0;
}

static long xm_gpio_ioctl(struct file *file, unsigned int cmd,
			  unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct xm_gpio_request req;
	struct xm_gpio_value val;
	unsigned long uhandle;
	bool created, out;
	int ret;

	switch (cmd) {
	case XM_GPIO_REQUEST:
		if (copy_from_user(&req, uarg, sizeof(req)))
			return -EFAULT;
		ret = xm_gpio_ioc_request(&req, &created);
		if (ret)
			return ret;
		if (copy_to_user(uarg, &req, sizeof(req))) {
			/* the caller never saw the handle: do not strand the pin */
			if (created)
				XmGpioApi_cancelRequest(req.handle);
			return -EFAULT;
		}
		return 0;

	case XM_GPIO_CANCEL_REQUEST:
		if (copy_from_user(&uhandle, uarg, sizeof(uhandle)))
			return -EFAULT;
		return XmGpioApi_cancelRequest(xm_gpio_user_handle(uhandle));

	case XM_GPIO_PRINT:
		xm_gpio_print();
		return 0;

	case XM_GPIO_CLEAR:
		xm_gpio_drop(true);
		return 0;

	case XM_GPIO_DIRECTION_GET:
	case XM_GPIO_DIRECTION_SET:
	case XM_GPIO_READ:
	case XM_GPIO_WRITE:
	case XM_GPIO_GROUP_READ:
	case XM_GPIO_GROUP_WRITE:
		if (copy_from_user(&val, uarg, sizeof(val)))
			return -EFAULT;
		ret = xm_gpio_ioc_value(_IOC_NR(cmd), &val, &out);
		if (ret || !out)
			return ret;
		return copy_to_user(uarg, &val, sizeof(val)) ? -EFAULT : 0;
	}
	return -ENOTTY;
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller: the AArch32 numbers and layouts (handles are 32 bits
 * there). PRINT and CLEAR have the same number in both widths.
 */
static long xm_gpio_compat_ioctl(struct file *file, unsigned int cmd,
				 unsigned long arg)
{
	void __user *uarg = compat_ptr(arg);
	struct xm_gpio_request32 req32;
	struct xm_gpio_value32 val32;
	struct xm_gpio_request req;
	struct xm_gpio_value val;
	bool created, out;
	u32 handle;
	int ret;

	switch (cmd) {
	case XM_IOC32(XM_GPIO_REQUEST, struct xm_gpio_request32):
		if (copy_from_user(&req32, uarg, sizeof(req32)))
			return -EFAULT;
		xm_gpio_request_from32(&req, &req32);
		ret = xm_gpio_ioc_request(&req, &created);
		if (ret)
			return ret;
		xm_gpio_request_to32(&req32, &req);
		if (copy_to_user(uarg, &req32, sizeof(req32))) {
			if (created)
				XmGpioApi_cancelRequest(req.handle);
			return -EFAULT;
		}
		return 0;

	case XM_IOC32(XM_GPIO_CANCEL_REQUEST, u32):
		if (copy_from_user(&handle, uarg, sizeof(handle)))
			return -EFAULT;
		return XmGpioApi_cancelRequest(handle);

	case XM_GPIO_PRINT:
	case XM_GPIO_CLEAR:
		return xm_gpio_ioctl(file, cmd, (unsigned long)uarg);

	case XM_IOC32(XM_GPIO_DIRECTION_GET, struct xm_gpio_value32):
	case XM_IOC32(XM_GPIO_DIRECTION_SET, struct xm_gpio_value32):
	case XM_IOC32(XM_GPIO_READ, struct xm_gpio_value32):
	case XM_IOC32(XM_GPIO_WRITE, struct xm_gpio_value32):
	case XM_IOC32(XM_GPIO_GROUP_READ, struct xm_gpio_value32):
	case XM_IOC32(XM_GPIO_GROUP_WRITE, struct xm_gpio_value32):
		if (copy_from_user(&val32, uarg, sizeof(val32)))
			return -EFAULT;
		val.handle = val32.handle;
		val.value = val32.value;
		ret = xm_gpio_ioc_value(_IOC_NR(cmd), &val, &out);
		if (ret || !out)
			return ret;
		val32.value = val.value;
		return copy_to_user(uarg, &val32, sizeof(val32)) ? -EFAULT : 0;
	}
	return -ENOTTY;
}

NVT_COMPAT_SIZE(struct xm_gpio_request32, 0x20);
NVT_COMPAT_SIZE(struct xm_gpio_value32, 0x08);
static_assert(XM_IOC32(XM_GPIO_REQUEST, struct xm_gpio_request32) == 0x40204701);
static_assert(XM_IOC32(XM_GPIO_CANCEL_REQUEST, u32) == 0x40044702);
static_assert(XM_IOC32(XM_GPIO_READ, struct xm_gpio_value32) == 0xc0084705);
#endif

static const struct file_operations xm_gpio_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= xm_gpio_ioctl,
	NVT_COMPAT_IOCTL(xm_gpio_compat_ioctl)
	.llseek		= noop_llseek,
};

static struct miscdevice xm_gpio_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= XM_GPIO_DEV_NAME,
	.fops	= &xm_gpio_fops,
};

static int __init xm_gpio_init(void)
{
	/* XM numbering must match the 5.10 gpio-nvt numbering */
	BUILD_BUG_ON(C_GPIO(0) != 0x00 || J_GPIO(0) != 0x20 ||
		     P_GPIO(0) != 0x40 || E_GPIO(0) != 0x60 ||
		     D_GPIO(0) != 0x80 || S_GPIO(0) != 0xa0);
	BUILD_BUG_ON(C_GPIO_NUM != 8 || J_GPIO_NUM != 5 || P_GPIO_NUM != 32 ||
		     E_GPIO_NUM != 16 || D_GPIO_NUM != 10 || S_GPIO_NUM != 36);

	return misc_register(&xm_gpio_misc);
}

static void __exit xm_gpio_exit(void)
{
	misc_deregister(&xm_gpio_misc);
	xm_gpio_drop(false);
	idr_destroy(&xm_gpio_idr);
}

module_init(xm_gpio_init);
module_exit(xm_gpio_exit);

MODULE_DESCRIPTION("Xiongmai GPIO access for NA51103 (open XmGpio)");
MODULE_LICENSE("GPL");
