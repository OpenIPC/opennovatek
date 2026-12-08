// SPDX-License-Identifier: GPL-2.0
/*
 * Open replacement for Xiongmai's XmRtc.ko: the external I2C real-time
 * clock of NA51103 DVR/NVR boards, either a BM8563 (PCF8563 compatible,
 * 7-bit address 0x51) or an RSM4337 (DS1337 compatible, 0x68), on the I2C
 * bus given by g_I2C.
 *
 * With CONFIG_RTC_CLASS the clock is an ordinary rtc-class device
 * (/dev/rtcN). Without it -- the NA51103 5.10 kernel has it off -- the
 * driver provides the classic misc /dev/rtc (minor 135) and a /dev/rtc0
 * alias, with RTC_RD_TIME and RTC_SET_TIME, which is all busybox hwclock and
 * XmServices_Mgr use.
 */
#define pr_fmt(fmt) "xm_rtc: " fmt

#include <linux/i2c.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/rtc.h>
#include <linux/slab.h>
#if !IS_ENABLED(CONFIG_RTC_CLASS)
#include <linux/capability.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/uaccess.h>
#endif

#include <nvt_compat.h>
#include "xm_rtc_regs.h"

static int g_I2C;
module_param(g_I2C, int, 0444);
MODULE_PARM_DESC(g_I2C, "I2C bus number the RTC is on (default 0)");

static int g_Addr = 0xa2;
module_param(g_Addr, int, 0444);
MODULE_PARM_DESC(g_Addr, "8-bit address of the chip probed first: 0xa2 BM8563 (default) or 0xd0 RSM4337; the other is tried next");

struct xm_rtc {
	struct i2c_client *client;
	enum xm_rtc_chip chip;
	struct mutex lock;
#if !IS_ENABLED(CONFIG_RTC_CLASS)
	struct miscdevice misc_rtc;
	struct miscdevice misc_rtc0;
#endif
};

/* ---- raw register access on an adapter -------------------------------- */

static int xm_rtc_read(struct i2c_adapter *adap, u16 addr, u8 reg,
		       u8 *buf, u16 len)
{
	struct i2c_msg msgs[2] = {
		{ .addr = addr, .flags = 0, .len = 1, .buf = &reg },
		{ .addr = addr, .flags = I2C_M_RD, .len = len, .buf = buf },
	};
	int ret = i2c_transfer(adap, msgs, 2);

	if (ret == 2)
		return 0;
	return ret < 0 ? ret : -EIO;
}

static int xm_rtc_write(struct i2c_adapter *adap, u16 addr, u8 reg,
			const u8 *buf, u16 len)
{
	u8 msg_buf[1 + XM_RTC_NREGS];
	struct i2c_msg msg = {
		.addr = addr, .flags = 0, .len = len + 1, .buf = msg_buf,
	};
	int ret;

	if (len > XM_RTC_NREGS)
		return -EINVAL;
	msg_buf[0] = reg;
	memcpy(&msg_buf[1], buf, len);
	ret = i2c_transfer(adap, &msg, 1);
	if (ret == 1)
		return 0;
	return ret < 0 ? ret : -EIO;
}

/* ---- chip detection ----------------------------------------------------- */

/*
 * BM8563: clear both control/status registers (clock running, no test
 * mode, alarm and timer interrupts off) and read them back.
 */
static int xm_rtc_probe_bm8563(struct i2c_adapter *adap)
{
	static const u8 zero[2];
	u16 addr = xm_rtc_layouts[XM_RTC_BM8563].addr;
	u8 ctrl[2];
	int tries, ret = -ENODEV;

	for (tries = 0; tries < 2; tries++) {
		ret = xm_rtc_write(adap, addr, 0x00, zero, 2);
		if (!ret)
			ret = xm_rtc_read(adap, addr, 0x00, ctrl, 2);
		if (ret)
			continue;
		/* STOP/TEST bits and flag bits stuck at one: not a BM8563 */
		if ((ctrl[0] & 0xa8) && (ctrl[1] & 0x1f)) {
			ret = -ENODEV;
			continue;
		}
		return 0;
	}
	return ret;
}

/*
 * RSM4337: clear the control register (oscillator enabled, alarms off) and
 * read it back. The oscillator-stop flag is left for read_time to see.
 */
static int xm_rtc_probe_rsm4337(struct i2c_adapter *adap)
{
	const struct xm_rtc_layout *l = &xm_rtc_layouts[XM_RTC_RSM4337];
	static const u8 zero;
	u8 ctrl;
	int ret;

	ret = xm_rtc_write(adap, l->addr, l->ctrl_reg, &zero, 1);
	if (!ret)
		ret = xm_rtc_read(adap, l->addr, l->ctrl_reg, &ctrl, 1);
	if (ret)
		return ret;
	return (ctrl & 0x9f) ? -ENODEV : 0;
}

static int xm_rtc_detect(struct i2c_adapter *adap, enum xm_rtc_chip *chip)
{
	static int (*const probe[XM_RTC_NCHIPS])(struct i2c_adapter *) = {
		[XM_RTC_BM8563] = xm_rtc_probe_bm8563,
		[XM_RTC_RSM4337] = xm_rtc_probe_rsm4337,
	};
	enum xm_rtc_chip first = g_Addr == 0xd0 ? XM_RTC_RSM4337 : XM_RTC_BM8563;
	enum xm_rtc_chip order[2] = { first, !first };
	int i;

	for (i = 0; i < 2; i++) {
		if (!probe[order[i]](adap)) {
			*chip = order[i];
			return 0;
		}
	}
	return -ENODEV;
}

/* ---- time access -------------------------------------------------------- */

static int xm_rtc_get(struct xm_rtc *rtc, struct rtc_time *tm)
{
	const struct xm_rtc_layout *l = &xm_rtc_layouts[rtc->chip];
	struct i2c_client *c = rtc->client;
	u8 regs[XM_RTC_NREGS];
	struct xm_rtc_tm t;
	int ret;

	mutex_lock(&rtc->lock);
	if (l->status_reg != 0xff) {
		u8 status;

		ret = xm_rtc_read(c->adapter, c->addr, l->status_reg, &status, 1);
		if (ret)
			goto out;
		if (status & l->stop_flag) {
			ret = -EINVAL;
			goto out;
		}
	}
	ret = xm_rtc_read(c->adapter, c->addr, l->time_reg, regs, sizeof(regs));
	if (ret)
		goto out;
	ret = xm_rtc_decode(rtc->chip, regs, &t);
out:
	mutex_unlock(&rtc->lock);
	if (ret) {
		if (ret == -EINVAL)
			dev_warn_ratelimited(&c->dev,
				"time not valid (clock stopped or never set)\n");
		return ret;
	}

	memset(tm, 0, sizeof(*tm));
	tm->tm_sec = t.sec;
	tm->tm_min = t.min;
	tm->tm_hour = t.hour;
	tm->tm_mday = t.mday;
	tm->tm_mon = t.mon;
	tm->tm_year = t.year;
	tm->tm_wday = t.wday;
	tm->tm_yday = rtc_year_days(t.mday, t.mon, t.year + 1900);
	return 0;
}

static int xm_rtc_set(struct xm_rtc *rtc, const struct rtc_time *tm)
{
	const struct xm_rtc_layout *l = &xm_rtc_layouts[rtc->chip];
	struct i2c_client *c = rtc->client;
	struct xm_rtc_tm t = {
		.sec = tm->tm_sec, .min = tm->tm_min, .hour = tm->tm_hour,
		.mday = tm->tm_mday, .mon = tm->tm_mon, .year = tm->tm_year,
	};
	u8 regs[XM_RTC_NREGS];
	int ret;

	ret = xm_rtc_encode(rtc->chip, &t, regs);
	if (ret)
		return ret;

	mutex_lock(&rtc->lock);
	ret = xm_rtc_write(c->adapter, c->addr, l->time_reg, regs, sizeof(regs));
	if (!ret && l->status_reg != 0xff) {
		u8 status;

		/* time is valid again: clear the oscillator-stop flag */
		ret = xm_rtc_read(c->adapter, c->addr, l->status_reg, &status, 1);
		if (!ret && (status & l->stop_flag)) {
			status &= ~l->stop_flag;
			ret = xm_rtc_write(c->adapter, c->addr, l->status_reg,
					   &status, 1);
		}
	}
	mutex_unlock(&rtc->lock);
	return ret;
}

#if IS_ENABLED(CONFIG_RTC_CLASS)

static int xm_rtc_read_time(struct device *dev, struct rtc_time *tm)
{
	return xm_rtc_get(dev_get_drvdata(dev), tm);
}

static int xm_rtc_set_time(struct device *dev, struct rtc_time *tm)
{
	return xm_rtc_set(dev_get_drvdata(dev), tm);
}

static const struct rtc_class_ops xm_rtc_ops = {
	.read_time = xm_rtc_read_time,
	.set_time = xm_rtc_set_time,
};

static int xm_rtc_register(struct xm_rtc *rtc)
{
	struct rtc_device *rd;

	rd = devm_rtc_allocate_device(&rtc->client->dev);
	if (IS_ERR(rd))
		return PTR_ERR(rd);
	rd->ops = &xm_rtc_ops;
	rd->range_min = RTC_TIMESTAMP_BEGIN_2000;
	rd->range_max = RTC_TIMESTAMP_END_2099;
	return rtc_register_device(rd);
}

static void xm_rtc_unregister(struct xm_rtc *rtc)
{
	/* devm releases the rtc device with the client */
}

#else /* misc /dev/rtc */

static struct xm_rtc *misc_to_rtc(struct file *file)
{
	struct miscdevice *m = file->private_data;

	if (m->minor == RTC_MINOR)
		return container_of(m, struct xm_rtc, misc_rtc);
	return container_of(m, struct xm_rtc, misc_rtc0);
}

static long xm_rtc_ioctl(struct file *file, unsigned int cmd,
			 unsigned long arg)
{
	struct xm_rtc *rtc = misc_to_rtc(file);
	void __user *uarg = (void __user *)arg;
	struct rtc_time tm;
	int ret;

	switch (cmd) {
	case RTC_RD_TIME:
		ret = xm_rtc_get(rtc, &tm);
		if (ret)
			return ret;
		return copy_to_user(uarg, &tm, sizeof(tm)) ? -EFAULT : 0;
	case RTC_SET_TIME:
		if (!capable(CAP_SYS_TIME))
			return -EACCES;
		if (copy_from_user(&tm, uarg, sizeof(tm)))
			return -EFAULT;
		return xm_rtc_set(rtc, &tm);
	default:
		return -ENOTTY;
	}
}

static const struct file_operations xm_rtc_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = xm_rtc_ioctl,
	NVT_COMPAT_PTR_IOCTL
	.llseek = no_llseek,
};

static int xm_rtc_register(struct xm_rtc *rtc)
{
	int ret;

	rtc->misc_rtc.minor = RTC_MINOR;
	rtc->misc_rtc.name = "rtc";
	rtc->misc_rtc.fops = &xm_rtc_fops;
	rtc->misc_rtc.parent = &rtc->client->dev;
	ret = misc_register(&rtc->misc_rtc);
	if (ret)
		return ret;

	rtc->misc_rtc0.minor = MISC_DYNAMIC_MINOR;
	rtc->misc_rtc0.name = "rtc0";
	rtc->misc_rtc0.fops = &xm_rtc_fops;
	rtc->misc_rtc0.parent = &rtc->client->dev;
	ret = misc_register(&rtc->misc_rtc0);
	if (ret)
		misc_deregister(&rtc->misc_rtc);
	return ret;
}

static void xm_rtc_unregister(struct xm_rtc *rtc)
{
	misc_deregister(&rtc->misc_rtc0);
	misc_deregister(&rtc->misc_rtc);
}

#endif

/* ---- i2c driver --------------------------------------------------------- */

static const struct i2c_device_id xm_rtc_ids[] = {
	{ "xm-bm8563", XM_RTC_BM8563 },
	{ "xm-rsm4337", XM_RTC_RSM4337 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, xm_rtc_ids);

static int xm_rtc_probe(struct i2c_client *client)
{
	const struct i2c_device_id *id = i2c_match_id(xm_rtc_ids, client);
	struct xm_rtc *rtc;
	int ret;

	if (!id)
		return -ENODEV;
	rtc = devm_kzalloc(&client->dev, sizeof(*rtc), GFP_KERNEL);
	if (!rtc)
		return -ENOMEM;
	rtc->client = client;
	rtc->chip = id->driver_data;
	mutex_init(&rtc->lock);
	i2c_set_clientdata(client, rtc);

	ret = xm_rtc_register(rtc);
	if (ret)
		return ret;
	dev_info(&client->dev, "%s RTC on i2c-%d at 0x%02x\n",
		 xm_rtc_layouts[rtc->chip].name, i2c_adapter_id(client->adapter),
		 client->addr);
	return 0;
}

static int xm_rtc_remove(struct i2c_client *client)
{
	xm_rtc_unregister(i2c_get_clientdata(client));
	return 0;
}

static struct i2c_driver xm_rtc_driver = {
	.driver = {
		.name = "xm_rtc",
	},
	.probe_new = xm_rtc_probe,
	.remove = xm_rtc_remove,
	.id_table = xm_rtc_ids,
};

static struct i2c_client *xm_rtc_client;

static int __init xm_rtc_init(void)
{
	struct i2c_board_info info = { };
	struct i2c_adapter *adap;
	enum xm_rtc_chip chip;
	int ret;

	if (g_Addr != 0xa2 && g_Addr != 0xd0) {
		pr_err("g_Addr=0x%x: must be 0xa2 or 0xd0\n", g_Addr);
		return -EINVAL;
	}

	ret = i2c_add_driver(&xm_rtc_driver);
	if (ret)
		return ret;

	adap = i2c_get_adapter(g_I2C);
	if (!adap) {
		pr_err("no I2C bus %d\n", g_I2C);
		ret = -ENODEV;
		goto err_driver;
	}

	ret = xm_rtc_detect(adap, &chip);
	if (ret) {
		pr_err("no BM8563 or RSM4337 answers on i2c-%d\n", g_I2C);
		goto err_adapter;
	}

	strscpy(info.type, xm_rtc_ids[chip].name, sizeof(info.type));
	info.addr = xm_rtc_layouts[chip].addr;
	xm_rtc_client = i2c_new_client_device(adap, &info);
	if (IS_ERR(xm_rtc_client)) {
		ret = PTR_ERR(xm_rtc_client);
		goto err_adapter;
	}
	if (!xm_rtc_client->dev.driver) {
		/* our probe failed; it has already logged why */
		ret = -ENODEV;
		goto err_client;
	}
	i2c_put_adapter(adap);
	return 0;

err_client:
	i2c_unregister_device(xm_rtc_client);
err_adapter:
	i2c_put_adapter(adap);
err_driver:
	i2c_del_driver(&xm_rtc_driver);
	return ret;
}
module_init(xm_rtc_init);

static void __exit xm_rtc_exit(void)
{
	i2c_unregister_device(xm_rtc_client);
	i2c_del_driver(&xm_rtc_driver);
}
module_exit(xm_rtc_exit);

MODULE_DESCRIPTION("BM8563/RSM4337 I2C RTC of Xiongmai NA51103 boards (XmRtc replacement)");
MODULE_LICENSE("GPL");
