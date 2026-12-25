// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmVideo: Xiongmai's board glue for the video input chips of the
 * NA51103 DVRs (vendor XmVideo.ko, loaded by /etc/loadpublic as
 * "insmod XmVideo.ko g_aResetGpio=2,26 g_I2C=1").
 *
 * At load: the chips' 27 MHz reference clocks (extclk, extclk2 from pll9)
 * and their pads' drive, a dummy I2C client on bus g_I2C (and g_I2C1 if
 * given) to hold the adapter, and a low-high pulse on the reset GPIO.
 * Then /dev/fvideodev gives user space one-byte register reads and writes
 * on those buses (include/xm/xm_video.h).
 *
 * Nothing here fails the load for missing hardware: a clock, bus or pin
 * that is not there is logged and the rest goes on, as with the vendor
 * module; reads through a missing bus return 0xff.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/uaccess.h>

#include <plat/pad.h>

#include <xm/xm_gpio.h>
#include <nvt_compat.h>
#include "xm_video_cmd.h"

static int g_aResetGpio[2] = { 0, 0x88 };
static int g_aResetGpio_num;
module_param_array(g_aResetGpio, int, &g_aResetGpio_num, 0444);
MODULE_PARM_DESC(g_aResetGpio, "reset pin of the video chips: group,num");

static int g_HostChipNum = 1;
module_param(g_HostChipNum, int, 0444);
MODULE_PARM_DESC(g_HostChipNum, "host chips (only 1 is supported, as in the vendor module)");

static int g_Addr = 0x60;
module_param(g_Addr, int, 0444);
MODULE_PARM_DESC(g_Addr, "8-bit I2C address of the placeholder clients");

static int g_I2C1 = -1;
module_param(g_I2C1, int, 0444);
MODULE_PARM_DESC(g_I2C1, "second I2C bus (-1: none)");

static int g_I2C;
module_param(g_I2C, int, 0444);
MODULE_PARM_DESC(g_I2C, "I2C bus of the video chips");

static struct i2c_client *xmv_client[2];	/* [enum xmv_bus] */
static struct clk *xmv_clk[2];			/* extclk, extclk2 when enabled */

/* one-byte read of reg; 1 on success */
static int xmv_i2c_read(struct i2c_client *c, const struct fvideo_reg *r, u8 *val)
{
	u8 reg = r->reg & 0xff;
	struct i2c_msg msg[2] = {
		{ .addr = xmv_addr7(r), .flags = 0, .len = 1, .buf = &reg },
		{ .addr = xmv_addr7(r), .flags = I2C_M_RD, .len = 1, .buf = val },
	};
	int ret = i2c_transfer(c->adapter, msg, 2);

	if (ret != 2) {
		pr_err_ratelimited("XmVideo: read failed, i2c-%d chip 0x%02x reg 0x%02x (%d)\n",
				   i2c_adapter_id(c->adapter), r->chip_addr & 0xff, reg, ret);
		return 0;
	}
	return 1;
}

static void xmv_i2c_write(struct i2c_client *c, const struct fvideo_reg *r)
{
	u8 buf[2];
	struct i2c_msg msg = { .addr = xmv_addr7(r), .flags = 0, .len = 2, .buf = buf };
	int ret;

	xmv_write_buf(r, buf);
	ret = i2c_transfer(c->adapter, &msg, 1);
	if (ret != 1)
		pr_err_ratelimited("XmVideo: write failed, i2c-%d chip 0x%02x reg 0x%02x (%d)\n",
				   i2c_adapter_id(c->adapter), r->chip_addr & 0xff, buf[0], ret);
}

static long xmv_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct xmv_cmd c = xmv_decode(cmd);
	void __user *uarg = (void __user *)arg;
	struct fvideo_table table;
	struct fvideo_reg r;
	struct i2c_client *client;
	u8 val = 0;

	switch (c.op) {
	case XMV_OP_NONE:
		pr_err_ratelimited("XmVideo: invalid cmd 0x%x\n", cmd);
		return -ENOTTY;
	case XMV_OP_IGNORE:
		if (copy_from_user(c.arg_size == sizeof(table) ? (void *)&table : (void *)&r,
				   uarg, c.arg_size))
			return -EFAULT;
		return 0;
	default:
		break;
	}

	if (copy_from_user(&r, uarg, sizeof(r)))
		return -EFAULT;
	client = xmv_client[c.bus];

	switch (c.op) {
	case XMV_OP_READ:
		r.data = xmv_read_result(client && xmv_i2c_read(client, &r, &val), val);
		break;
	case XMV_OP_WRITE:
		if (client)
			xmv_i2c_write(client, &r);
		udelay(300);	/* the vendor's settle time after each write */
		return 0;
	case XMV_OP_ZERO:
		r.data = 0;
		break;
	default:
		return -ENOTTY;
	}
	if (copy_to_user(uarg, &r, sizeof(r)))
		return -EFAULT;
	return 0;
}

static ssize_t xmv_read(struct file *file, char __user *buf, size_t len, loff_t *ppos)
{
	return 0;
}

static ssize_t xmv_write(struct file *file, const char __user *buf, size_t len, loff_t *ppos)
{
	return 0;
}

static const struct file_operations xmv_fops = {
	.owner		= THIS_MODULE,
	.read		= xmv_read,
	.write		= xmv_write,
	.unlocked_ioctl	= xmv_ioctl,
	NVT_COMPAT_PTR_IOCTL
	.llseek		= noop_llseek,
};

static struct miscdevice xmv_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "fvideodev",
	.fops	= &xmv_fops,
};

static void xmv_clocks_init(void)
{
	struct clk *parent, *clk;
	unsigned int step;

	parent = clk_get(NULL, XMV_EXTCLK_PARENT);
	if (IS_ERR(parent)) {
		pr_err("XmVideo: no clock %s, extclk left as it is\n", XMV_EXTCLK_PARENT);
		return;
	}
	for (step = 0; step < XMV_EXTCLK_STEPS; step++) {
		const char *name = xmv_extclk_name(step);

		if (pad_set_drivingsink(xmv_extclk_pad(step), XMV_PAD_DRIVE))
			pr_warn("XmVideo: ext_clk#%u: cannot set pad drive\n", step);
		if (xmv_clk[step & 1])
			continue;	/* the vendor goes over each clock twice */
		clk = clk_get(NULL, name);
		if (IS_ERR(clk)) {
			pr_err("XmVideo: no clock %s\n", name);
			continue;
		}
		if (clk_set_parent(clk, parent) < 0)
			pr_err("XmVideo: %s: cannot set parent %s\n", name, XMV_EXTCLK_PARENT);
		else if (clk_set_rate(clk, XMV_EXTCLK_RATE) < 0)
			pr_err("XmVideo: %s: cannot set rate\n", name);
		if (clk_prepare_enable(clk)) {
			pr_err("XmVideo: %s: cannot enable\n", name);
			clk_put(clk);
			continue;
		}
		xmv_clk[step & 1] = clk;
	}
	clk_put(parent);
}

static void xmv_clocks_exit(void)
{
	int i;

	for (i = 0; i < 2; i++) {
		if (xmv_clk[i]) {
			clk_disable_unprepare(xmv_clk[i]);
			clk_put(xmv_clk[i]);
			xmv_clk[i] = NULL;
		}
	}
}

static struct i2c_client *xmv_client_init(int bus)
{
	struct i2c_adapter *adap = i2c_get_adapter(bus);
	struct i2c_client *c;

	if (!adap) {
		pr_err("XmVideo: no I2C bus %d\n", bus);
		return NULL;
	}
	c = i2c_new_dummy_device(adap, (g_Addr & 0xff) >> 1);
	i2c_put_adapter(adap);
	if (IS_ERR(c)) {
		pr_err("XmVideo: i2c-%d: cannot add client 0x%02x (%ld)\n",
		       bus, g_Addr & 0xff, PTR_ERR(c));
		return NULL;
	}
	return c;
}

static int __init xmv_init(void)
{
	int ret;

	if (g_HostChipNum != 1)
		pr_warn("XmVideo: g_HostChipNum=%d ignored, one host chip\n", g_HostChipNum);

	ret = misc_register(&xmv_misc);
	if (ret) {
		pr_err("XmVideo: cannot register /dev/fvideodev (%d)\n", ret);
		return ret;
	}

	xmv_clocks_init();

	xmv_client[XMV_BUS_MAIN] = xmv_client_init(g_I2C);
	if (g_I2C1 != -1)
		xmv_client[XMV_BUS_SECOND] = xmv_client_init(g_I2C1);

	/* reset pulse: low 10 ms, then high */
	if (XmGpioApi_setLow("xmvideo_reset", g_aResetGpio[0], g_aResetGpio[1], 0) ||
	    (msleep(10), XmGpioApi_setHigh("xmvideo_reset", g_aResetGpio[0],
					   g_aResetGpio[1], 0)))
		pr_warn("XmVideo: reset pin %d,%d not driven\n", g_aResetGpio[0], g_aResetGpio[1]);
	msleep(10);

	pr_info("XmVideo: /dev/fvideodev ready (i2c-%d%s)\n", g_I2C,
		xmv_client[XMV_BUS_SECOND] ? " and a second bus" : "");
	return 0;
}

static void __exit xmv_exit(void)
{
	int i;

	misc_deregister(&xmv_misc);
	for (i = 0; i < 2; i++)
		if (xmv_client[i])
			i2c_unregister_device(xmv_client[i]);
	xmv_clocks_exit();
}

module_init(xmv_init);
module_exit(xmv_exit);
MODULE_DESCRIPTION("Xiongmai NA51103 video chip glue: /dev/fvideodev (open XmVideo)");
MODULE_LICENSE("GPL");
