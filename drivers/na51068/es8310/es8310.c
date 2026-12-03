// SPDX-License-Identifier: GPL-2.0
/*
 * open_es8310: replacement for Xiongmai's NA51068 extdrv/es8310.ko (NBD80N32RA-KL
 * NVR): the ES8310 audio codec on an I2C bus bit-banged over two GPIOs
 * (GPIO 20 = SCL, GPIO 21 = SDA), at 7-bit 0x10 or 0x11 depending on the
 * board's strap. /dev/ES8310dev runs the codec start-up sequence for Sofia.
 *
 * The start-up sequence and its two address variants are NA51103's XmEs8310
 * ones (shared: ../../na51103/XmEs8310/es8310_seq.c); the NA51068 module
 * differs in the node name, the ioctl numbers (their size field says 4
 * although 12 bytes are copied), the pins and the TOP pinmux it sets.
 * The 4.9 kernel has no i2c-algo-bit, so the bus is driven here.
 */
#undef pr_fmt	/* kcompat.h has pulled in printk.h already */
#define pr_fmt(fmt) "es8310: " fmt

#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>

#include <xm/xm68_board.h>
#include "es8310_cmd.h"
#include "../../na51103/XmEs8310/es8310_seq.h"

static int g_Scl = 20;
module_param(g_Scl, int, 0444);
MODULE_PARM_DESC(g_Scl, "Linux GPIO of the codec's SCL (default 20)");

static int g_Sda = 21;
module_param(g_Sda, int, 0444);
MODULE_PARM_DESC(g_Sda, "Linux GPIO of the codec's SDA (default 21)");

static bool g_Pinmux = true;
module_param(g_Pinmux, bool, 0444);
MODULE_PARM_DESC(g_Pinmux, "set TOP's pinmux as the vendor module does (EXTCLK off, I2C 0x11010, SSP |= 0x1000)");

#define ES_HALF_US	5	/* half an SCL period: 100 kHz */

static struct {
	enum es8310_variant variant;
	struct mutex lock;
} es;

/* ---- bit-banged bus ------------------------------------------------------ */

static void es_sda(int v)
{
	if (v)
		gpio_direction_input(g_Sda);
	else
		gpio_direction_output(g_Sda, 0);
	udelay(ES_HALF_US);
}

static void es_scl(int v)
{
	gpio_set_value(g_Scl, v);
	udelay(ES_HALF_US);
}

static void es_start(void)
{
	es_sda(1);
	es_scl(1);
	es_sda(0);
	es_scl(0);
}

static void es_stop(void)
{
	es_sda(0);
	es_scl(1);
	es_sda(1);
}

/* 0 when the slave acknowledged */
static int es_send(u8 b)
{
	int i, nak;

	for (i = 7; i >= 0; i--) {
		es_sda((b >> i) & 1);
		es_scl(1);
		es_scl(0);
	}
	es_sda(1);
	es_scl(1);
	nak = gpio_get_value(g_Sda);
	es_scl(0);
	return nak ? -ENXIO : 0;
}

static u8 es_recv_last(void)
{
	u8 b = 0;
	int i;

	es_sda(1);
	for (i = 0; i < 8; i++) {
		es_scl(1);
		b = (b << 1) | !!gpio_get_value(g_Sda);
		es_scl(0);
	}
	es_sda(1);	/* NACK: last byte */
	es_scl(1);
	es_scl(0);
	return b;
}

static int es_bus_get(void)
{
	int ret = gpio_request_one(g_Scl, GPIOF_OUT_INIT_HIGH, "es8310 scl");

	if (ret)
		return ret;
	ret = gpio_request_one(g_Sda, GPIOF_IN, "es8310 sda");
	if (ret)
		gpio_free(g_Scl);
	return ret;
}

static void es_bus_put(void)
{
	gpio_free(g_Sda);
	gpio_free(g_Scl);
}

static int es_xfer_write(u8 addr7, u8 reg, u8 val)
{
	int ret = es_bus_get();

	if (ret)
		return ret;
	es_start();
	ret = es_send(addr7 << 1);
	if (!ret)
		ret = es_send(reg);
	if (!ret)
		ret = es_send(val);
	es_stop();
	es_bus_put();
	return ret;
}

static int es_xfer_read(u8 addr7, u8 reg)
{
	int ret = es_bus_get();

	if (ret)
		return ret;
	es_start();
	ret = es_send(addr7 << 1);
	if (!ret)
		ret = es_send(reg);
	if (!ret) {
		es_start();
		ret = es_send((addr7 << 1) | 1);
	}
	if (!ret)
		ret = es_recv_last();
	es_stop();
	es_bus_put();
	return ret;
}

static int es_write(u8 reg, u8 val)
{
	return es_xfer_write(ES8310_ADDR(es.variant), reg, val);
}

static int es_read(u8 reg)
{
	return es_xfer_read(ES8310_ADDR(es.variant), reg);
}

static int es_run_init(void)
{
	unsigned int i;
	int ret;

	for (i = 0; i < es8310_init_seq_len; i++) {
		const struct es8310_step *s = &es8310_init_seq[i];

		if (s->when == ES8310_DELAY) {
			msleep(s->val);
			continue;
		}
		if (!es8310_step_applies(s, es.variant))
			continue;
		ret = es_write(s->reg, s->val);
		if (ret) {
			pr_err("init: write 0x%02x = 0x%02x failed: %d\n", s->reg, s->val, ret);
			return ret;
		}
	}
	pr_info("acodec init is ok!\n");
	return 0;
}

/* register 0 takes 0x03 and reads it back at that address: the codec is there */
static int es_try_variant(enum es8310_variant v)
{
	u8 a = ES8310_ADDR(v);
	int orig = es_xfer_read(a, 0x00);

	if (orig < 0 || es_xfer_write(a, 0x00, 0x03) || es_xfer_read(a, 0x00) != 0x03)
		return -ENODEV;
	msleep(10);
	es_xfer_write(a, 0x00, orig);
	es.variant = v;
	return 0;
}

/* ---- /dev/ES8310dev ------------------------------------------------------- */

static long es_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct es8310_reg r;
	int ret;

	switch (es8310_cmd(cmd)) {
	case ES8310_CMD_INIT:
		mutex_lock(&es.lock);
		ret = es_run_init();
		mutex_unlock(&es.lock);
		return ret;
	case ES8310_CMD_WRITE:
		if (copy_from_user(&r, uarg, sizeof(r)))
			return -EFAULT;
		mutex_lock(&es.lock);
		ret = es_write(r.reg & 0xff, r.value & 0xff);
		mutex_unlock(&es.lock);
		return ret;
	case ES8310_CMD_READ:
		if (copy_from_user(&r, uarg, sizeof(r)))
			return -EFAULT;
		mutex_lock(&es.lock);
		ret = es_read(r.reg & 0xff);
		mutex_unlock(&es.lock);
		if (ret < 0)
			return ret;
		r.value = (u32)ret;
		return copy_to_user(uarg, &r, sizeof(r)) ? -EFAULT : 0;
	default:
		return -ENOTTY;
	}
}

static const struct file_operations es_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= es_ioctl,
	.compat_ioctl	= es_ioctl,
	.llseek		= no_llseek,
};

static struct miscdevice es_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= ES8310_DEV_NAME,
	.fops	= &es_fops,
};

static void es_pinmux(void)
{
	if (!g_Pinmux)
		return;
	if (xm68_pinmux_rmw(XM68_PIN_FUNC_EXTCLK, 0, 0) ||
	    xm68_pinmux_rmw(XM68_PIN_FUNC_I2C, 0, ES8310_PINMUX_I2C) ||
	    xm68_pinmux_rmw(XM68_PIN_FUNC_SSP, ~0u, ES8310_PINMUX_SSP))
		pr_warn("pinmux not set\n");
}

static int __init es_init(void)
{
	int ret;

	if (g_Scl < 0 || g_Sda < 0 || g_Scl == g_Sda)
		return -EINVAL;
	mutex_init(&es.lock);
	es_pinmux();
	if (es_try_variant(ES8310_AT_10) && es_try_variant(ES8310_AT_11)) {
		pr_err("no ES8310 answers at 0x10 or 0x11 (GPIO %d/%d)\n", g_Scl, g_Sda);
		return -ENODEV;
	}
	pr_info("ES8310 at 0x%02x\n", ES8310_ADDR(es.variant));
	ret = misc_register(&es_misc);
	if (ret)
		pr_err("cannot register /dev/%s: %d\n", ES8310_DEV_NAME, ret);
	return ret;
}
module_init(es_init);

static void __exit es_exit(void)
{
	misc_deregister(&es_misc);
}
module_exit(es_exit);

MODULE_DESCRIPTION("ES8310 codec on GPIO I2C of Xiongmai NA51068 boards (es8310 replacement)");
MODULE_LICENSE("GPL");
