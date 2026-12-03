// SPDX-License-Identifier: GPL-2.0
/*
 * open_rtc_BM: replacement for Xiongmai's NA51068 extdrv/rtc_BM.ko, the
 * board's external RTC: a BM8563 (PCF8563 compatible, 7-bit 0x51) or an
 * RSM4337 (DS1337 compatible, 0x68) on one of the SoC's FTIIC010 buses
 * (bus 0 on NT98321 boards, bus 1 on NT98323 boards, where Xiongmai ships a
 * separate "rtc_BM_323" build). The SoC's own RTC (rtc-na51068, built into
 * the kernel) stays /dev/rtc0; this one is the misc device /dev/rtc_BM8563,
 * which Sofia opens with the RTC_RD_TIME/RTC_SET_TIME ioctls.
 *
 * The chips' register layouts and the time coding (the standard one, and the
 * vendor's tm_year/tm_mon-as-is one read back) are NA51103's XmRtc code,
 * shared from ../../na51103/XmRtc/xm_rtc_regs.c.
 */
#undef pr_fmt	/* kcompat.h has pulled in printk.h already */
#define pr_fmt(fmt) "rtc_BM: " fmt

#include <linux/capability.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/i2c.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/rtc.h>
#include <linux/uaccess.h>

#include <xm/xm68_board.h>
#include <xm/xm68_plan.h>
#include "rtc_bm_cmd.h"
#include "../../na51103/XmRtc/xm_rtc_regs.h"

static int g_I2C = -1;
module_param(g_I2C, int, 0444);
MODULE_PARM_DESC(g_I2C, "I2C bus of the RTC (-1: from the chip, NT98321 0, NT98323 1)");

static int g_Addr = 0xa2;
module_param(g_Addr, int, 0444);
MODULE_PARM_DESC(g_Addr, "8-bit address of the chip probed first: 0xa2 BM8563 (default) or 0xd0 RSM4337");

static struct i2c_adapter *bm_adap;
static enum xm_rtc_chip bm_chip;
static DEFINE_MUTEX(bm_lock);

static int bm_read(u16 addr, u8 reg, u8 *buf, int len)
{
	struct i2c_msg msg[2] = {
		{ .addr = addr, .flags = 0, .len = 1, .buf = &reg },
		{ .addr = addr, .flags = I2C_M_RD, .len = len, .buf = buf },
	};
	int ret = i2c_transfer(bm_adap, msg, 2);

	return ret == 2 ? 0 : (ret < 0 ? ret : -EIO);
}

static int bm_write(u16 addr, u8 reg, const u8 *buf, int len)
{
	u8 b[1 + XM_RTC_NREGS];
	struct i2c_msg msg = { .addr = addr, .flags = 0, .len = len + 1, .buf = b };
	int ret;

	if (len > XM_RTC_NREGS)
		return -EINVAL;
	b[0] = reg;
	memcpy(b + 1, buf, len);
	ret = i2c_transfer(bm_adap, &msg, 1);
	return ret == 1 ? 0 : (ret < 0 ? ret : -EIO);
}

/* BM8563: clear both control registers and read them back (twice, as the vendor) */
static int bm_probe_bm8563(void)
{
	static const u8 zero[2];
	u16 addr = xm_rtc_layouts[XM_RTC_BM8563].addr;
	u8 ctrl[2];
	int tries, ret = -ENODEV;

	for (tries = 0; tries < 2; tries++) {
		ret = bm_write(addr, 0x00, zero, 2);
		if (!ret)
			ret = bm_read(addr, 0x00, ctrl, 2);
		if (ret)
			continue;
		if (rtc_bm_bm8563_stuck(ctrl[0], ctrl[1])) {
			ret = -ENODEV;
			continue;
		}
		return 0;
	}
	return ret;
}

/* RSM4337: clear the control register and read it back */
static int bm_probe_rsm4337(void)
{
	const struct xm_rtc_layout *l = &xm_rtc_layouts[XM_RTC_RSM4337];
	static const u8 zero;
	u8 ctrl;
	int ret;

	ret = bm_write(l->addr, l->ctrl_reg, &zero, 1);
	if (!ret)
		ret = bm_read(l->addr, l->ctrl_reg, &ctrl, 1);
	if (ret)
		return ret;
	return rtc_bm_rsm4337_stuck(ctrl) ? -ENODEV : 0;
}

static int bm_detect(void)
{
	enum xm_rtc_chip first = g_Addr == 0xd0 ? XM_RTC_RSM4337 : XM_RTC_BM8563;
	enum xm_rtc_chip order[2] = { first, !first };
	int i;

	for (i = 0; i < 2; i++) {
		int ret = order[i] == XM_RTC_BM8563 ? bm_probe_bm8563() : bm_probe_rsm4337();

		if (!ret) {
			bm_chip = order[i];
			return 0;
		}
	}
	return -ENODEV;
}

/* ---- time ----------------------------------------------------------------- */

static int bm_get(struct rtc_bm_time *out)
{
	const struct xm_rtc_layout *l = &xm_rtc_layouts[bm_chip];
	u8 regs[XM_RTC_NREGS], status;
	struct xm_rtc_tm t;
	int ret;

	mutex_lock(&bm_lock);
	ret = bm_read(l->addr, l->time_reg, regs, XM_RTC_NREGS);
	if (!ret && l->status_reg != 0xff) {
		ret = bm_read(l->addr, l->status_reg, &status, 1);
		if (!ret && (status & l->stop_flag)) {
			pr_warn_ratelimited("%s oscillator stopped: set the time\n", l->name);
			ret = -EINVAL;
		}
	}
	mutex_unlock(&bm_lock);
	if (ret)
		return ret;
	ret = xm_rtc_decode(bm_chip, regs, &t);
	if (ret) {
		pr_warn_ratelimited("%s holds no valid time: set the time\n", l->name);
		return ret;
	}
	rtc_bm_from_tm(&t, out);
	return 0;
}

static int bm_set(const struct rtc_bm_time *in)
{
	const struct xm_rtc_layout *l = &xm_rtc_layouts[bm_chip];
	u8 regs[XM_RTC_NREGS], status;
	struct xm_rtc_tm t;
	int ret;

	rtc_bm_to_tm(in, &t);
	ret = xm_rtc_encode(bm_chip, &t, regs);
	if (ret)
		return ret;
	mutex_lock(&bm_lock);
	ret = bm_write(l->addr, l->time_reg, regs, XM_RTC_NREGS);
	if (!ret && l->status_reg != 0xff) {
		ret = bm_read(l->addr, l->status_reg, &status, 1);
		if (!ret && (status & l->stop_flag)) {
			status &= ~l->stop_flag;
			ret = bm_write(l->addr, l->status_reg, &status, 1);
		}
	}
	mutex_unlock(&bm_lock);
	return ret;
}

/* ---- /dev/rtc_BM8563 ------------------------------------------------------ */

static long bm_raw(void __user *uarg, bool read)
{
	struct rtc_bm_raw r;
	int ret;

	if (copy_from_user(&r, uarg, sizeof(r)))
		return -EFAULT;
	mutex_lock(&bm_lock);
	if (read)
		ret = bm_read(r.dev_addr >> 1, r.reg & 0xff, &r.data, 1);
	else
		ret = bm_write(r.dev_addr >> 1, r.reg & 0xff, &r.data, 1);
	mutex_unlock(&bm_lock);
	if (ret || !read)
		return ret;
	return copy_to_user(uarg, &r, sizeof(r)) ? -EFAULT : 0;
}

static long bm_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct rtc_bm_time tm;
	int ret;

	switch (cmd) {
	case RTC_RD_TIME:
		memset(&tm, 0, sizeof(tm));
		ret = bm_get(&tm);
		if (ret)
			return ret;
		return copy_to_user(uarg, &tm, RTC_BM_TIME_COPY) ? -EFAULT : 0;
	case RTC_SET_TIME:
		if (!capable(CAP_SYS_TIME))
			return -EACCES;
		memset(&tm, 0, sizeof(tm));
		if (copy_from_user(&tm, uarg, RTC_BM_TIME_COPY))
			return -EFAULT;
		return bm_set(&tm);
	case RTC_BM_RAW_WRITE:
		if (!capable(CAP_SYS_RAWIO))
			return -EPERM;
		return bm_raw(uarg, false);
	case RTC_BM_RAW_READ:
		return bm_raw(uarg, true);
	default:
		return -ENOTTY;
	}
}

static const struct file_operations bm_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= bm_ioctl,
	.compat_ioctl	= bm_ioctl,
	.llseek		= no_llseek,
};

static struct miscdevice bm_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "rtc_BM8563",
	.fops	= &bm_fops,
};

static int __init bm_init(void)
{
	int ret;

	if (g_I2C < 0)
		g_I2C = xm68_plan_for(xm68_board_chip()).rtc_bus;
	bm_adap = i2c_get_adapter(g_I2C);
	if (!bm_adap) {
		pr_err("no I2C bus %d\n", g_I2C);
		return -ENODEV;
	}
	ret = bm_detect();
	if (ret) {
		pr_err("no BM8563 or RSM4337 on i2c-%d\n", g_I2C);
		goto err;
	}
	ret = misc_register(&bm_misc);
	if (ret)
		goto err;
	pr_info("%s on i2c-%d\n", xm_rtc_layouts[bm_chip].name, g_I2C);
	return 0;
err:
	i2c_put_adapter(bm_adap);
	return ret;
}
module_init(bm_init);

static void __exit bm_exit(void)
{
	misc_deregister(&bm_misc);
	i2c_put_adapter(bm_adap);
}
module_exit(bm_exit);

MODULE_DESCRIPTION("External BM8563/RSM4337 RTC /dev/rtc_BM8563 of Xiongmai NA51068 boards (rtc_BM replacement)");
MODULE_LICENSE("GPL");
