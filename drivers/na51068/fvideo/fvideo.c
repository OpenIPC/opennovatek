// SPDX-License-Identifier: GPL-2.0
/*
 * open_fvideo: replacement for Xiongmai's NA51068 extdrv/fvideo.ko, the
 * board glue of the video input chips (the NVP61xx AHD decoders behind the
 * capture ports): their 27 MHz reference clocks, their reset pin, and
 * /dev/fvideodev, through which Sofia reads and writes their registers on
 * one of the SoC's FTIIC010 buses.
 *
 * The user interface is NA51103's XmVideo one (command decoding shared from
 * ../../na51103/XmVideo/xm_video_cmd.h); the hardware set-up differs: TOP's
 * EXTCLK pinmux, ext0_clk/ext1_clk from pll10, the pads' drive, and the
 * reset on a plain kernel GPIO. Which bus and clocks depends on the chip
 * (include/xm/xm68_plan.h), taken from the board's device tree unless the
 * parameters say otherwise.
 */
#undef pr_fmt	/* kcompat.h has pulled in printk.h already */
#define pr_fmt(fmt) "fvideo: " fmt

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>

#include <xm/xm68_board.h>
#include <xm/xm68_plan.h>
#include "../../na51103/XmVideo/xm_video_cmd.h"

static int g_I2C = -1;
module_param(g_I2C, int, 0444);
MODULE_PARM_DESC(g_I2C, "I2C bus of the video chips (-1: from the chip, NT98321 1, NT98323 0)");

static int g_I2C1 = -1;
module_param(g_I2C1, int, 0444);
MODULE_PARM_DESC(g_I2C1, "bus of commands 3 and 4 (-1: none, as the vendor module)");

static int g_ExtClk = -1;
module_param(g_ExtClk, int, 0444);
MODULE_PARM_DESC(g_ExtClk, "reference clocks: bit 0 ext0_clk, bit 1 ext1_clk (-1: from the chip)");

static int g_ResetGpio = XM68_VIDEO_RESET_GPIO;
module_param(g_ResetGpio, int, 0444);
MODULE_PARM_DESC(g_ResetGpio, "Linux GPIO of the decoders' reset (default 106 = GPIO_3(10); -1: none)");

#define FV_WRITE_SETTLE_US	600	/* after each register write, as the vendor */
#define FV_RESET_PULSE_US	200

static struct i2c_adapter *fv_adap[2];	/* [enum xmv_bus] */
static struct clk *fv_clk[2];		/* ext0_clk, ext1_clk when enabled */
static DEFINE_MUTEX(fv_lock);

/* one-byte read of reg; 1 on success */
static int fv_read(struct i2c_adapter *a, const struct fvideo_reg *r, u8 *val)
{
	u8 reg = r->reg & 0xff;
	struct i2c_msg msg[2] = {
		{ .addr = xmv_addr7(r), .flags = 0, .len = 1, .buf = &reg },
		{ .addr = xmv_addr7(r), .flags = I2C_M_RD, .len = 1, .buf = val },
	};
	int ret = i2c_transfer(a, msg, 2);

	if (ret != 2)
		pr_err_ratelimited("i2c-%d 0x%02x: read of 0x%02x failed (%d)\n",
				   a->nr, r->chip_addr & 0xff, reg, ret);
	return ret == 2;
}

static void fv_write(struct i2c_adapter *a, const struct fvideo_reg *r)
{
	u8 buf[2];
	struct i2c_msg msg = { .addr = xmv_addr7(r), .flags = 0, .len = 2, .buf = buf };
	int ret;

	xmv_write_buf(r, buf);
	ret = i2c_transfer(a, &msg, 1);
	if (ret != 1)
		pr_err_ratelimited("i2c-%d 0x%02x: write of 0x%02x failed (%d)\n",
				   a->nr, r->chip_addr & 0xff, buf[0], ret);
	usleep_range(FV_WRITE_SETTLE_US, FV_WRITE_SETTLE_US + 100);
}

static long fv_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct xmv_cmd c = xmv_decode(cmd);
	void __user *uarg = (void __user *)arg;
	struct fvideo_table table;
	struct fvideo_reg r;
	struct i2c_adapter *a;
	u8 val = 0;

	if (c.op == XMV_OP_NONE)
		return -ENOTTY;
	if (c.arg_size == sizeof(table))
		return copy_from_user(&table, uarg, sizeof(table)) ? -EFAULT : 0;
	if (copy_from_user(&r, uarg, sizeof(r)))
		return -EFAULT;

	a = fv_adap[c.bus];
	switch (c.op) {
	case XMV_OP_READ:
		mutex_lock(&fv_lock);
		r.data = xmv_read_result(a && fv_read(a, &r, &val), val);
		mutex_unlock(&fv_lock);
		break;
	case XMV_OP_WRITE:
		if (a) {
			mutex_lock(&fv_lock);
			fv_write(a, &r);
			mutex_unlock(&fv_lock);
		}
		return 0;
	case XMV_OP_ZERO:
		r.data = 0;
		break;
	default:
		return 0;
	}
	return copy_to_user(uarg, &r, sizeof(r)) ? -EFAULT : 0;
}

static ssize_t fv_rw(struct file *file, char __user *buf, size_t len, loff_t *ppos)
{
	return 0;
}

static ssize_t fv_wr(struct file *file, const char __user *buf, size_t len, loff_t *ppos)
{
	return 0;
}

static const struct file_operations fv_fops = {
	.owner		= THIS_MODULE,
	.read		= fv_rw,
	.write		= fv_wr,
	.unlocked_ioctl	= fv_ioctl,
	.compat_ioctl	= fv_ioctl,
	.llseek		= no_llseek,
};

static struct miscdevice fv_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "fvideodev",
	.fops	= &fv_fops,
};

/* ext<n>_clk from pll10 at 27 MHz, its pad at 12 mA */
static void fv_clock_init(unsigned int n)
{
	static const char *const name[2] = { "ext0_clk", "ext1_clk" };
	static const u32 pad[2] = { XM68_PAD_X_EXT0_CLK, XM68_PAD_X_EXT1_CLK };
	struct clk *clk, *parent;
	int ret;

	clk = clk_get(NULL, name[n]);
	if (IS_ERR(clk)) {
		pr_warn("no %s (%ld)\n", name[n], PTR_ERR(clk));
		return;
	}
	parent = clk_get(NULL, "pll10");
	if (!IS_ERR(parent)) {
		if (clk_set_parent(clk, parent))
			pr_warn("%s: cannot take pll10\n", name[n]);
		clk_put(parent);
	}
	if (clk_set_rate(clk, XM68_VIDEO_RATE))
		pr_warn("%s: cannot set %u Hz\n", name[n], XM68_VIDEO_RATE);
	ret = clk_prepare_enable(clk);
	if (ret) {
		pr_warn("%s: enable failed (%d)\n", name[n], ret);
		clk_put(clk);
		return;
	}
	fv_clk[n] = clk;
	if (pad_set_drivingsink(pad[n], XM68_PAD_DRIVE_12MA))
		pr_warn("%s: pad drive not set\n", name[n]);
}

static void fv_clocks_exit(void)
{
	int i;

	for (i = 0; i < 2; i++) {
		if (fv_clk[i]) {
			clk_disable_unprepare(fv_clk[i]);
			clk_put(fv_clk[i]);
			fv_clk[i] = NULL;
		}
	}
}

/* reset pulse: high, low for 200 us, high */
static void fv_reset(void)
{
	int ret;

	if (g_ResetGpio < 0)
		return;
	ret = gpio_request_one(g_ResetGpio, GPIOF_OUT_INIT_HIGH, "nvp61xx_rstb");
	if (ret) {
		pr_warn("reset GPIO %d: %d\n", g_ResetGpio, ret);
		return;
	}
	gpio_set_value(g_ResetGpio, 0);
	udelay(FV_RESET_PULSE_US);
	gpio_set_value(g_ResetGpio, 1);
	gpio_free(g_ResetGpio);
	udelay(FV_RESET_PULSE_US);
}

static struct i2c_adapter *fv_bus(int nr)
{
	struct i2c_adapter *a;

	if (nr < 0)
		return NULL;
	a = i2c_get_adapter(nr);
	if (!a)
		pr_warn("no I2C bus %d: its commands read 0x%02x\n", nr, FVIDEO_READ_FAILED);
	return a;
}

static int __init fv_init(void)
{
	enum xm68_chip chip = xm68_board_chip();
	struct xm68_plan plan = xm68_plan_for(chip);
	unsigned int extclk;
	int ret, i;

	if (g_I2C < 0)
		g_I2C = plan.video_bus;
	extclk = g_ExtClk < 0 ? plan.extclk : (unsigned int)g_ExtClk & 3;
	pr_info("%s: bus %d, %d decoders, clocks 0x%x\n",
		chip == XM68_CHIP_NT98323 ? "NT98323" :
		chip == XM68_CHIP_NT98321 ? "NT98321" : "chip unknown (NT98321 set-up)",
		g_I2C, plan.video_decoders, extclk);

	fv_adap[XMV_BUS_MAIN] = fv_bus(g_I2C);
	fv_adap[XMV_BUS_SECOND] = fv_bus(g_I2C1);

	if (xm68_pinmux_rmw(XM68_PIN_FUNC_EXTCLK, ~0u, xm68_extclk_pinmux(extclk)))
		pr_warn("EXTCLK pinmux not set\n");
	for (i = 0; i < 2; i++)
		if (extclk & (1u << i))
			fv_clock_init(i);
	fv_reset();

	ret = misc_register(&fv_misc);
	if (ret) {
		pr_err("cannot register /dev/fvideodev: %d\n", ret);
		goto err;
	}
	return 0;
err:
	fv_clocks_exit();
	for (i = 0; i < 2; i++)
		if (fv_adap[i])
			i2c_put_adapter(fv_adap[i]);
	return ret;
}
module_init(fv_init);

static void __exit fv_exit(void)
{
	int i;

	misc_deregister(&fv_misc);
	fv_clocks_exit();
	for (i = 0; i < 2; i++)
		if (fv_adap[i])
			i2c_put_adapter(fv_adap[i]);
}
module_exit(fv_exit);

MODULE_DESCRIPTION("Video input chips' clocks, reset and /dev/fvideodev on Xiongmai NA51068 boards (fvideo replacement)");
MODULE_LICENSE("GPL");
