// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmE2prom: replacement for Xiongmai's XmE2prom.ko, the board EEPROM
 * (AT24C08, 1 KiB, at 8-bit address 0xa0) on a GPIO-I2C bus from
 * open_XmGpioI2c. Sofia's libXMcrypto keeps its encrypted licence/HWID
 * block there and reads it through /dev/at24c16.
 *
 * At load the default bus (module parameters g_aSCL/g_aSDA) is checked
 * for the vendor's signature bytes 0xd2, 0xd4 at addresses 0 and 1; if
 * they are not there yet they are written and read back, as the vendor
 * module did on every boot. No answer means no EEPROM and no device.
 *
 * Locking: e2_lock serialises everything (handle table and transfers).
 * EEPROM accesses are rare and slow, so one lock is enough.
 */
#define pr_fmt(fmt) "xm_e2prom: " fmt

#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/idr.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include <xm/xm_common.h>
#include <xm/xm_compat.h>
#include <xm/xm_e2prom.h>
#include <xm/xm_gpioi2c.h>
#include <xm/xm_pins.h>

#include "e2prom_layout.h"

#define E2_DEFAULT_SIZE		1024	/* AT24C08 */
#define E2_DEFAULT_PAGE		16
#define E2_DEFAULT_TIMEOUT_MS	20
#define E2_DEFAULT_DEMUX	0x1a000	/* updis | slow, as the vendor */
#define E2_SIGNATURE_DEV	0xa0
#define E2_SIGNATURE0		0xd2
#define E2_SIGNATURE1		0xd4

static int g_aSCL[2] = { 0xff, 0xff };
static int g_aSCL_n;
module_param_array(g_aSCL, int, &g_aSCL_n, 0444);
MODULE_PARM_DESC(g_aSCL, "EEPROM clock pin as group,num (no default; AHB/NBD boards: 2,20)");

static int g_aSDA[2] = { 0xff, 0xff };
static int g_aSDA_n;
module_param_array(g_aSDA, int, &g_aSDA_n, 0444);
MODULE_PARM_DESC(g_aSDA, "EEPROM data pin as group,num (no default; AHB/NBD boards: 2,21)");

struct e2_node {
	u32 handle;
	struct xm_e2prom_request req;	/* copy; req.i2c.handle is the bus */
};

static DEFINE_MUTEX(e2_lock);
static DEFINE_IDR(e2_idr);

/* --- handles -------------------------------------------------------------- */

static bool e2_same_pins(const struct xm_gpioi2c_request *a,
			 const struct xm_gpioi2c_request *b)
{
	return a->scl.group == b->scl.group && a->scl.num == b->scl.num &&
	       a->sda.group == b->sda.group && a->sda.num == b->sda.num;
}

/* *created: a new reservation (not one of the same pins handed out again) */
static int e2_request_locked(struct xm_e2prom_request *req, int fixed, bool *created)
{
	struct e2_node *node;
	int id, ret;

	ret = e2_geometry_check(req->size, req->page_size);
	if (ret)
		return ret;

	idr_for_each_entry(&e2_idr, node, id) {
		if (e2_same_pins(&node->req.i2c, &req->i2c)) {
			*created = false;
			req->handle = node->handle;
			req->i2c = node->req.i2c;
			return 0;
		}
	}

	node = kzalloc(sizeof(*node), GFP_KERNEL);
	if (!node)
		return -ENOMEM;

	ret = XmGpioI2cApi_request(&req->i2c, fixed);
	if (ret) {
		pr_err("bus GPIO%d_%d/GPIO%d_%d: %d\n", req->i2c.scl.group,
		       req->i2c.scl.num, req->i2c.sda.group, req->i2c.sda.num,
		       ret);
		kfree(node);
		return ret;
	}

	id = idr_alloc(&e2_idr, node, 1, 0, GFP_KERNEL);
	if (id < 0) {
		XmGpioI2cApi_cancelRequest(req->i2c.handle);
		kfree(node);
		return id;
	}
	node->handle = id;
	req->handle = id;
	node->req = *req;
	*created = true;
	return 0;
}

static void e2_release_locked(struct e2_node *node)
{
	int ret = XmGpioI2cApi_cancelRequest(node->req.i2c.handle);

	if (ret)
		pr_warn("releasing bus GPIO%d_%d: %d\n",
			node->req.i2c.scl.group, node->req.i2c.scl.num, ret);
	idr_remove(&e2_idr, node->handle);
	kfree(node);
}

static int e2_request(struct xm_e2prom_request *req, int fixed, bool *created)
{
	int ret;

	if (!req)
		return -EINVAL;
	mutex_lock(&e2_lock);
	ret = e2_request_locked(req, fixed, created);
	mutex_unlock(&e2_lock);
	return ret;
}

int XmE2promApi_request(struct xm_e2prom_request *req, int fixed)
{
	bool created;

	return e2_request(req, fixed, &created);
}
EXPORT_SYMBOL_GPL(XmE2promApi_request);

int XmE2promApi_cancelRequest(unsigned long handle)
{
	struct e2_node *node;
	int ret = -ENOENT;

	mutex_lock(&e2_lock);
	node = handle && handle <= INT_MAX ? idr_find(&e2_idr, handle) : NULL;
	if (node) {
		e2_release_locked(node);
		ret = 0;
	}
	mutex_unlock(&e2_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(XmE2promApi_cancelRequest);

/* --- transfers -------------------------------------------------------------- */

static int e2_bus_xfer(struct e2_node *node, bool read, u8 bus_addr,
		       u8 word, u8 *data, u32 len, u32 delay_us)
{
	struct xm_i2c_msg msg = {
		.addr_bytes = 1,
		.dev_addr = bus_addr,
		.reg_addr_bytes = 1,
		.reg_addr = word,
		.len = len,
		.data = data,
		.delay_us = delay_us,
	};
	struct xm_i2c_rw rw = {
		.handle = node->req.i2c.handle,
		.count = 1,
		.msgs = &msg,
	};

	return read ? XmGpioI2cApi_read(&rw) : XmGpioI2cApi_write(&rw);
}

static int e2_read_locked(struct e2_node *node, struct xm_i2c_msg *m)
{
	u32 len;
	int ret;

	ret = e2_read_len(node->req.size, m->reg_addr, m->len, &len);
	if (ret)
		return ret;
	m->len = len;
	if (!len)
		return 0;
	if (!m->data)
		return -EINVAL;
	return e2_bus_xfer(node, true, e2_bus_addr(m->dev_addr, m->reg_addr),
			   e2_word_addr(m->reg_addr), m->data, len,
			   m->delay_us);
}

static int e2_write_locked(struct e2_node *node, const struct xm_i2c_msg *m)
{
	u32 addr = m->reg_addr, done = 0;
	int ret;

	ret = e2_write_check(node->req.size, addr, m->len);
	if (ret)
		return ret;
	if (m->len && !m->data)
		return -EINVAL;

	while (done < m->len) {
		u32 n = e2_chunk_len(addr, m->len - done, node->req.page_size);
		u8 bus = e2_bus_addr(m->dev_addr, addr);

		ret = e2_bus_xfer(node, false, bus, e2_word_addr(addr),
				  m->data + done, n, m->delay_us);
		if (ret)
			return ret;
		/* the part NACKs its address until the write cycle is over */
		ret = XmGpioI2cApi_pollACK(node->req.i2c.handle, bus,
					   node->req.timeout_ms);
		if (ret) {
			pr_err_ratelimited("write cycle at 0x%03x: %d\n",
					   addr, ret);
			return ret;
		}
		addr += n;
		done += n;
	}
	return 0;
}

static int e2_rw(struct xm_i2c_rw *rw, bool read)
{
	struct e2_node *node;
	u32 i;
	int ret = 0;

	if (!rw || (rw->count && !rw->msgs))
		return -EINVAL;

	mutex_lock(&e2_lock);
	node = rw->handle && rw->handle <= INT_MAX ? idr_find(&e2_idr, rw->handle) : NULL;
	if (!node) {
		ret = -ENOENT;
		goto out;
	}
	for (i = 0; i < rw->count && !ret; i++)
		ret = read ? e2_read_locked(node, &rw->msgs[i]) :
			     e2_write_locked(node, &rw->msgs[i]);
out:
	mutex_unlock(&e2_lock);
	return ret;
}

int XmE2promApi_read(struct xm_i2c_rw *rw)
{
	return e2_rw(rw, true);
}
EXPORT_SYMBOL_GPL(XmE2promApi_read);

int XmE2promApi_write(struct xm_i2c_rw *rw)
{
	return e2_rw(rw, false);
}
EXPORT_SYMBOL_GPL(XmE2promApi_write);

int XmE2promApi_init(void)
{
	return 0;
}
EXPORT_SYMBOL_GPL(XmE2promApi_init);

int XmE2promApi_destroy(void)
{
	struct e2_node *node;
	int id;

	mutex_lock(&e2_lock);
	idr_for_each_entry(&e2_idr, node, id)
		e2_release_locked(node);
	mutex_unlock(&e2_lock);
	return 0;
}
EXPORT_SYMBOL_GPL(XmE2promApi_destroy);

/* --- the default EEPROM (module parameters), "old type" access ------------ */

static int e2_default_handle(unsigned long *handle)
{
	struct xm_e2prom_request req = {
		.i2c = {
			.speed = XM_GPIOI2C_SPEED_FAST,
			.scl = { .group = g_aSCL[0], .num = g_aSCL[1],
				 .demux_ctrl = E2_DEFAULT_DEMUX },
			.sda = { .group = g_aSDA[0], .num = g_aSDA[1],
				 .demux_ctrl = E2_DEFAULT_DEMUX },
		},
		.size = E2_DEFAULT_SIZE,
		.page_size = E2_DEFAULT_PAGE,
		.timeout_ms = E2_DEFAULT_TIMEOUT_MS,
	};
	int ret;

	if (xm_gpio_to_linux(g_aSCL[0], g_aSCL[1]) < 0 ||
	    xm_gpio_to_linux(g_aSDA[0], g_aSDA[1]) < 0)
		return -ENODEV;	/* pins not given at load */
	ret = XmE2promApi_request(&req, 1);
	if (!ret)
		*handle = req.handle;
	return ret;
}

static int e2_default_xfer(bool read, u8 dev, u32 reg, u8 *data, u32 *len)
{
	struct xm_i2c_msg msg = {
		.addr_bytes = 1,
		.dev_addr = dev,
		.reg_addr = reg,
		.len = *len,
		.data = data,
	};
	struct xm_i2c_rw rw = { .count = 1, .msgs = &msg };
	int ret;

	ret = e2_default_handle(&rw.handle);
	if (ret)
		return ret;
	ret = read ? XmE2promApi_read(&rw) : XmE2promApi_write(&rw);
	*len = msg.len;
	return ret;
}

static long e2_old_byte(void __user *uarg, bool read)
{
	struct xm_e2prom_byte b;
	u32 len = 1;
	int ret;

	if (copy_from_user(&b, uarg, sizeof(b)))
		return -EFAULT;
	ret = e2_default_xfer(read, b.dev_addr, b.reg, &b.data, &len);
	if (ret || !read)
		return ret;
	return copy_to_user(uarg, &b, sizeof(b)) ? -EFAULT : 0;
}

static long e2_old_page(void __user *uarg, bool read)
{
	struct xm_e2prom_page *p;
	long ret;

	p = memdup_user(uarg, sizeof(*p));
	if (IS_ERR(p))
		return PTR_ERR(p);
	if (!p->len || p->len > sizeof(p->data)) {
		ret = -EINVAL;
		goto out;
	}
	ret = e2_default_xfer(read, p->dev_addr, p->reg, p->data, &p->len);
	if (!ret && read && copy_to_user(uarg, p, sizeof(*p)))
		ret = -EFAULT;
out:
	kfree(p);
	return ret;
}

static long e2_old_page256(void __user *uarg)
{
	struct xm_e2prom_page256 *p;
	long ret = -EINVAL;

	p = memdup_user(uarg, sizeof(*p));
	if (IS_ERR(p))
		return PTR_ERR(p);
	if (p->len && p->len <= sizeof(p->data))
		ret = e2_default_xfer(false, p->dev_addr & 0xff, p->reg,
				      p->data, &p->len);
	kfree(p);
	return ret;
}

/* old type 12/13 on a kernel copy of the buffer description */
static long e2_old_buf_core(u8 dev, u32 reg, void __user *udata, u32 blen,
			    bool read)
{
	u32 len;
	u8 *data;
	long ret;

	if (!blen || blen > E2_MAX_SIZE)
		return -EINVAL;
	if (read) {
		data = kzalloc(blen, GFP_KERNEL);
		if (!data)
			return -ENOMEM;
	} else {
		data = memdup_user(udata, blen);
		if (IS_ERR(data))
			return PTR_ERR(data);
	}
	len = blen;
	ret = e2_default_xfer(read, dev, reg, data, &len);
	/* the bytes past the end of the device read as 0, as allocated */
	if (!ret && read && copy_to_user(udata, data, blen))
		ret = -EFAULT;
	kfree(data);
	return ret;
}

static long e2_old_buf(void __user *uarg, bool read)
{
	struct xm_e2prom_buf b;

	if (copy_from_user(&b, uarg, sizeof(b)))
		return -EFAULT;
	return e2_old_buf_core(b.dev_addr, b.reg, (void __user *)b.data,
			       b.len, read);
}

/* --- /dev/at24c16 ---------------------------------------------------------------- */

static long xm_e2prom_ioctl(struct file *file, unsigned int cmd,
			    unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct xm_e2prom_request req;
	unsigned long handle;
	bool created;
	int ret;

	switch (cmd) {
	case XM_E2PROM_REQUEST:
		if (copy_from_user(&req, uarg, sizeof(req)))
			return -EFAULT;
		ret = e2_request(&req, 0, &created);
		if (ret)
			return ret;
		if (copy_to_user(uarg, &req, sizeof(req))) {
			/* the caller never saw the handle: undo a reservation made for it */
			if (created)
				XmE2promApi_cancelRequest(req.handle);
			return -EFAULT;
		}
		return 0;
	case XM_E2PROM_CANCEL_REQUEST:
		if (copy_from_user(&handle, uarg, sizeof(handle)))
			return -EFAULT;
		return XmE2promApi_cancelRequest(handle);
	case XM_E2PROM_READ:
		return XmComm_I2C_processReadWrite(uarg, XmE2promApi_read, 1);
	case XM_E2PROM_WRITE:
		return XmComm_I2C_processReadWrite(uarg, XmE2promApi_write, 0);
	case XM_E2PROM_OLD_WRITE_BYTE:
		return e2_old_byte(uarg, false);
	case XM_E2PROM_OLD_READ_BYTE:
		return e2_old_byte(uarg, true);
	case XM_E2PROM_OLD_WRITE_PAGE:
		return e2_old_page(uarg, false);
	case XM_E2PROM_OLD_READ_PAGE:
		return e2_old_page(uarg, true);
	case XM_E2PROM_OLD_WRITE_PAGE256:
		return e2_old_page256(uarg);
	case XM_E2PROM_OLD_WRITE_BUF:
		return e2_old_buf(uarg, false);
	case XM_E2PROM_OLD_READ_BUF:
		return e2_old_buf(uarg, true);
	default:
		return -ENOTTY;
	}
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller: the AArch32 numbers and layouts. CANCEL has the same
 * number in both widths but a 32-bit handle here; READ / WRITE go to
 * XmComm_I2C_processReadWrite(), which reads a compat task's AArch32
 * xm_i2c_rw itself; old types 7..11 are laid out alike, 12/13 carry a
 * pointer.
 */
static long xm_e2prom_compat_ioctl(struct file *file, unsigned int cmd,
				   unsigned long arg)
{
	void __user *uarg = compat_ptr(arg);
	struct xm_e2prom_request32 req32;
	struct xm_e2prom_request req;
	struct xm_e2prom_buf32 b32;
	u32 handle;
	bool created;
	int ret;

	switch (cmd) {
	case XM_IOC32(XM_E2PROM_REQUEST, struct xm_e2prom_request32):
		if (copy_from_user(&req32, uarg, sizeof(req32)))
			return -EFAULT;
		req.handle = req32.handle;
		xm_gpioi2c_request_from32(&req.i2c, &req32.i2c);
		req.size = req32.size;
		req.page_size = req32.page_size;
		req.timeout_ms = req32.timeout_ms;
		ret = e2_request(&req, 0, &created);
		if (ret)
			return ret;
		req32.handle = req.handle;
		xm_gpioi2c_request_to32(&req32.i2c, &req.i2c);
		if (copy_to_user(uarg, &req32, sizeof(req32))) {
			if (created)
				XmE2promApi_cancelRequest(req.handle);
			return -EFAULT;
		}
		return 0;
	case XM_E2PROM_CANCEL_REQUEST:
		if (copy_from_user(&handle, uarg, sizeof(handle)))
			return -EFAULT;
		return XmE2promApi_cancelRequest(handle);
	case XM_IOC32(XM_E2PROM_READ, struct xm_i2c_rw32):
		return XmComm_I2C_processReadWrite(uarg, XmE2promApi_read, 1);
	case XM_IOC32(XM_E2PROM_WRITE, struct xm_i2c_rw32):
		return XmComm_I2C_processReadWrite(uarg, XmE2promApi_write, 0);
	case XM_E2PROM_OLD_WRITE_BYTE:
	case XM_E2PROM_OLD_READ_BYTE:
	case XM_E2PROM_OLD_WRITE_PAGE:
	case XM_E2PROM_OLD_READ_PAGE:
	case XM_E2PROM_OLD_WRITE_PAGE256:
		return xm_e2prom_ioctl(file, cmd, (unsigned long)uarg);
	case XM_E2PROM_OLD_WRITE_BUF:
	case XM_E2PROM_OLD_READ_BUF:
		if (copy_from_user(&b32, uarg, sizeof(b32)))
			return -EFAULT;
		return e2_old_buf_core(b32.dev_addr, b32.reg,
				       compat_ptr(b32.data), b32.len,
				       cmd == XM_E2PROM_OLD_READ_BUF);
	default:
		return -ENOTTY;
	}
}

NVT_COMPAT_SIZE(struct xm_e2prom_request32, 0x58);
NVT_COMPAT_SIZE(struct xm_e2prom_buf32, 0x14);
static_assert(XM_IOC32(XM_E2PROM_REQUEST, struct xm_e2prom_request32) == 0x40584501);
static_assert(XM_IOC32(XM_E2PROM_READ, struct xm_i2c_rw32) == 0xc00c4503);
static_assert(XM_IOC32(XM_E2PROM_WRITE, struct xm_i2c_rw32) == 0x400c4504);
#endif

static const struct file_operations xm_e2prom_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = xm_e2prom_ioctl,
	NVT_COMPAT_IOCTL(xm_e2prom_compat_ioctl)
	.llseek = no_llseek,
};

static struct miscdevice xm_e2prom_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = XM_E2PROM_DEV_NAME,
	.fops = &xm_e2prom_fops,
};

/* --- load ------------------------------------------------------------------------------------ */

static int e2_byte(bool read, u32 addr, u8 *val)
{
	u32 len = 1;

	return e2_default_xfer(read, E2_SIGNATURE_DEV, addr, val, &len);
}

/*
 * The vendor wrote 0xd2/0xd4 to addresses 0/1 and read them back on every
 * load. The open driver first looks whether they are already there (an
 * absent device reads 0xff), so a board that was booted with the vendor
 * firmware once costs no further write cycles; the result is the same.
 */
static int e2_probe(void)
{
	static const u8 sig[2] = { E2_SIGNATURE0, E2_SIGNATURE1 };
	u8 v[2] = { 0, 0 };
	u32 i;
	int ret;

	ret = e2_byte(true, 0, &v[0]);
	if (!ret)
		ret = e2_byte(true, 1, &v[1]);
	if (ret)
		return ret;
	if (v[0] == sig[0] && v[1] == sig[1])
		return 0;

	for (i = 0; i < 2; i++) {
		u8 w = sig[i], r = 0;

		ret = e2_byte(false, i, &w);
		if (!ret)
			ret = e2_byte(true, i, &r);
		pr_info("signature byte %u: 0x%02x vs 0x%02x\n", i, w, r);
		if (ret)
			return ret;
		if (r != w)
			return -ENODEV;
	}
	return 0;
}

static int __init xm_e2prom_init(void)
{
	int ret;

	if (g_aSCL_n == 1 || g_aSDA_n == 1) {
		pr_err("g_aSCL/g_aSDA take group,num\n");
		return -EINVAL;
	}

	ret = e2_probe();
	if (ret) {
		pr_err("no EEPROM on GPIO%d_%d/GPIO%d_%d (%d)\n",
		       g_aSCL[0], g_aSCL[1], g_aSDA[0], g_aSDA[1], ret);
		goto err;
	}

	ret = misc_register(&xm_e2prom_misc);
	if (ret)
		goto err;
	pr_info("EEPROM on GPIO%d_%d <SCL>, GPIO%d_%d <SDA>\n",
		g_aSCL[0], g_aSCL[1], g_aSDA[0], g_aSDA[1]);
	return 0;

err:
	XmE2promApi_destroy();
	return ret == -ENODEV || ret == -ETIMEDOUT ? -ENODEV : ret;
}
module_init(xm_e2prom_init);

static void __exit xm_e2prom_exit(void)
{
	misc_deregister(&xm_e2prom_misc);
	XmE2promApi_destroy();
	idr_destroy(&e2_idr);
}
module_exit(xm_e2prom_exit);

MODULE_DESCRIPTION("AT24C08/16 EEPROM on Xiongmai GPIO-I2C (XmE2prom replacement)");
MODULE_LICENSE("GPL");
