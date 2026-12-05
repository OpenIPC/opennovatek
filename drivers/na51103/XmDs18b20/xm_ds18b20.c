// SPDX-License-Identifier: GPL-2.0
/*
 * Open replacement for Xiongmai's XmDs18b20.ko: one DS18B20 temperature
 * sensor on a GPIO-driven 1-Wire bus (E_GPIO 13, Linux GPIO 109, unless
 * g_aDQ says otherwise), read through ioctl 1 on /dev/XmDs18b20.
 *
 * The line is driven open-drain by hand: low = output 0, high = input with
 * the board's pull-up. Slot timings are the standard 1-Wire ones; only the
 * few tens of microseconds around each bit are spent with interrupts off.
 *
 * Each read waits for the conversion started by the previous one (or one
 * started now, if there is none), reads and CRC-checks the scratchpad and
 * starts the next conversion, so readings spaced a conversion time apart
 * do not block.
 */
#define pr_fmt(fmt) "XmDs18b20: " fmt

#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/init.h>
#include <linux/irqflags.h>
#include <linux/jiffies.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>

#include <xm/xm_pins.h>
#include <xm/xm_ds18b20.h>
#include <nvt_compat.h>

#include "ds18b20_calc.h"

static int g_aDQ[2] = { 3, 13 };
static int g_aDQ_n;
module_param_array(g_aDQ, int, &g_aDQ_n, 0444);
MODULE_PARM_DESC(g_aDQ, "1-Wire data pin as group,num (default 3,13 = E_GPIO13; not in the vendor module, which has it fixed)");

#define DS18B20_READ_TRIES	3

static struct {
	struct mutex lock;		/* the bus and the fields below */
	struct gpio_desc *dq;
	int gpio;
	bool converting;		/* a Convert T is in progress */
	unsigned long conv_done;	/* jiffies when it is over */
	u8 config;			/* last configuration byte seen */
} ow;

/* ---- 1-Wire bit level --------------------------------------------------- */

static inline void dq_low(void)
{
	gpiod_direction_output_raw(ow.dq, 0);
}

static inline void dq_release(void)
{
	gpiod_direction_input(ow.dq);
}

static inline int dq_get(void)
{
	return gpiod_get_raw_value(ow.dq);
}

/* Reset pulse; returns true if a device answered with a presence pulse. */
static bool ow_reset(void)
{
	unsigned long flags;
	bool present;

	dq_release();
	udelay(5);
	if (!dq_get())
		return false;		/* line held low: shorted or no pull-up */

	dq_low();
	usleep_range(500, 600);		/* tRSTL >= 480 us */
	local_irq_save(flags);
	dq_release();
	udelay(70);			/* sample inside the presence pulse */
	present = !dq_get();
	local_irq_restore(flags);
	usleep_range(430, 500);		/* rest of tRSTH */
	return present;
}

static void ow_write_bit(int bit)
{
	unsigned long flags;

	local_irq_save(flags);
	dq_low();
	if (bit) {
		udelay(6);
		dq_release();
		local_irq_restore(flags);
		udelay(64);
	} else {
		udelay(60);
		dq_release();
		local_irq_restore(flags);
		udelay(10);
	}
}

static int ow_read_bit(void)
{
	unsigned long flags;
	int bit;

	local_irq_save(flags);
	dq_low();
	udelay(6);
	dq_release();
	udelay(9);			/* sample before 15 us from the edge */
	bit = dq_get();
	local_irq_restore(flags);
	udelay(55);
	return bit;
}

static void ow_write_byte(u8 v)
{
	int i;

	for (i = 0; i < 8; i++, v >>= 1)
		ow_write_bit(v & 1);
}

static u8 ow_read_byte(void)
{
	u8 v = 0;
	int i;

	for (i = 0; i < 8; i++)
		if (ow_read_bit())
			v |= 1 << i;
	return v;
}

/* ---- DS18B20 commands --------------------------------------------------- */

static int ds18b20_start_conversion(void)
{
	if (!ow_reset())
		return -ENODEV;
	ow_write_byte(DS18B20_SKIP_ROM);
	ow_write_byte(DS18B20_CONVERT_T);
	ow.converting = true;
	ow.conv_done = jiffies + msecs_to_jiffies(ds18b20_conv_ms(ow.config));
	return 0;
}

static int ds18b20_read_scratchpad(u8 s[DS18B20_SCRATCH_LEN])
{
	int i;

	if (!ow_reset())
		return -ENODEV;
	ow_write_byte(DS18B20_SKIP_ROM);
	ow_write_byte(DS18B20_READ_SCRATCH);
	for (i = 0; i < DS18B20_SCRATCH_LEN; i++)
		s[i] = ow_read_byte();
	return ds18b20_scratch_ok(s) ? 0 : -EIO;
}

/* Temperature in whole degC; called with ow.lock held. */
static int ds18b20_measure(s16 *celsius)
{
	u8 s[DS18B20_SCRATCH_LEN];
	long left;
	int ret, i;

	if (!ow.converting) {
		ret = ds18b20_start_conversion();
		if (ret)
			return ret;
	}
	left = (long)(ow.conv_done - jiffies);
	if (left > 0)
		msleep(jiffies_to_msecs(left) + 1);
	ow.converting = false;

	for (i = 0; i < DS18B20_READ_TRIES; i++) {
		ret = ds18b20_read_scratchpad(s);
		if (ret != -EIO)
			break;
	}
	if (ret)
		return ret;

	ow.config = s[DS18B20_CONFIG];
	*celsius = ds18b20_celsius(s);
	/* have the next reading ready by the time it is asked for */
	ds18b20_start_conversion();
	return 0;
}

/* ---- /dev/XmDs18b20 ----------------------------------------------------- */

static long xm_ds18b20_ioctl(struct file *file, unsigned int cmd,
			     unsigned long arg)
{
	s16 __user *uarg = (s16 __user *)arg;
	s16 temp;
	int ret;

	if (cmd != XM_DS18B20_GET_TEMP)
		return -ENOTTY;

	mutex_lock(&ow.lock);
	ret = ds18b20_measure(&temp);
	mutex_unlock(&ow.lock);
	if (ret)
		return ret;
	return put_user(temp, uarg);
}

static const struct file_operations xm_ds18b20_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = xm_ds18b20_ioctl,
	NVT_COMPAT_PTR_IOCTL
	.llseek = no_llseek,
};

static struct miscdevice xm_ds18b20_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "XmDs18b20",
	.fops = &xm_ds18b20_fops,
};

static int __init xm_ds18b20_init(void)
{
	int ret;

	if (g_aDQ_n == 1) {
		pr_err("g_aDQ needs group,num\n");
		return -EINVAL;
	}
	ow.gpio = xm_gpio_to_linux(g_aDQ[0], g_aDQ[1]);
	if (ow.gpio < 0) {
		pr_err("g_aDQ=%d,%d is not a GPIO\n", g_aDQ[0], g_aDQ[1]);
		return -EINVAL;
	}

	mutex_init(&ow.lock);
	ow.config = 0x7f;		/* power-on default: 12 bits */

	ret = gpio_request_one(ow.gpio, GPIOF_IN, "XmDs18b20_Wire");
	if (ret) {
		pr_err("GPIO%d_%d (%d) request failed: %d\n",
		       g_aDQ[0], g_aDQ[1], ow.gpio, ret);
		return ret;
	}
	ow.dq = gpio_to_desc(ow.gpio);

	ret = misc_register(&xm_ds18b20_misc);
	if (ret) {
		gpio_free(ow.gpio);
		return ret;
	}

	mutex_lock(&ow.lock);
	ret = ds18b20_start_conversion();
	mutex_unlock(&ow.lock);
	if (ret)
		pr_warn("no DS18B20 answers on GPIO%d_%d (%d)\n",
			g_aDQ[0], g_aDQ[1], ow.gpio);
	else
		pr_info("DS18B20 on GPIO%d_%d (%d)\n", g_aDQ[0], g_aDQ[1], ow.gpio);
	return 0;
}
module_init(xm_ds18b20_init);

static void __exit xm_ds18b20_exit(void)
{
	misc_deregister(&xm_ds18b20_misc);
	gpio_free(ow.gpio);
}
module_exit(xm_ds18b20_exit);

MODULE_DESCRIPTION("DS18B20 on a GPIO 1-Wire line of Xiongmai NA51103 boards (XmDs18b20 replacement)");
MODULE_LICENSE("GPL");
