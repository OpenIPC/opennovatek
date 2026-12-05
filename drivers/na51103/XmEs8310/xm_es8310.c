// SPDX-License-Identifier: GPL-2.0
/*
 * Open replacement for Xiongmai's XmEs8310.ko: the ES8310 audio codec of
 * NA51103 NVR boards, on an I2C bus bit-banged over two GPIOs (P_GPIO 8 =
 * SCL, P_GPIO 9 = SDA by default), at 7-bit address 0x10 or 0x11.
 *
 * The bus is an i2c-algo-bit adapter. The GPIOs are requested only for the
 * duration of each transfer, as the vendor module did, so other drivers
 * that bit-bang the same pins keep working. SDA is driven open-drain by
 * hand (low = output 0, high = input), SCL push-pull.
 *
 * /dev/xm_es8310 has three ioctls: INIT runs the codec start-up sequence
 * (the only one the vendor application uses), READ_REG and WRITE_REG access
 * single registers.
 */
#define pr_fmt(fmt) "xm_es8310: " fmt

#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/i2c-algo-bit.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>

#include <xm/xm_pins.h>
#include <xm/xm_es8310.h>
#include <nvt_compat.h>

#include "es8310_seq.h"

static int g_aEs8310SCL[2] = { 2, 8 };
static int g_aEs8310SCL_n;
module_param_array(g_aEs8310SCL, int, &g_aEs8310SCL_n, 0444);
MODULE_PARM_DESC(g_aEs8310SCL, "I2C clock pin as group,num (default 2,8 = P_GPIO8)");

static int g_aEs8310SDA[2] = { 2, 9 };
static int g_aEs8310SDA_n;
module_param_array(g_aEs8310SDA, int, &g_aEs8310SDA_n, 0444);
MODULE_PARM_DESC(g_aEs8310SDA, "I2C data pin as group,num (default 2,9 = P_GPIO9)");

static struct {
	int scl, sda;			/* Linux GPIO numbers */
	struct gpio_desc *scl_d, *sda_d;
	struct i2c_algo_bit_data bit;
	struct i2c_adapter adap;
	struct i2c_client *codec;
	enum es8310_variant variant;
	struct mutex lock;		/* register sequences */
} es;

/* ---- bit-banged bus ------------------------------------------------------ */

static void es_setsda(void *data, int state)
{
	if (state)
		gpiod_direction_input(es.sda_d);
	else
		gpiod_direction_output_raw(es.sda_d, 0);
}

static void es_setscl(void *data, int state)
{
	gpiod_set_raw_value(es.scl_d, state);
}

static int es_getsda(void *data)
{
	return gpiod_get_raw_value(es.sda_d);
}

static int es_pre_xfer(struct i2c_adapter *adap)
{
	int ret;

	ret = gpio_request_one(es.scl, GPIOF_OUT_INIT_HIGH, "XmEs8310 SCL");
	if (ret)
		return ret;
	ret = gpio_request_one(es.sda, GPIOF_IN, "XmEs8310 SDA");
	if (ret) {
		gpio_free(es.scl);
		return ret;
	}
	return 0;
}

static void es_post_xfer(struct i2c_adapter *adap)
{
	gpio_free(es.sda);
	gpio_free(es.scl);
}

/* ---- codec access --------------------------------------------------------- */

static int es_write(u8 reg, u8 val)
{
	return i2c_smbus_write_byte_data(es.codec, reg, val);
}

static int es_read(u8 reg)
{
	return i2c_smbus_read_byte_data(es.codec, reg);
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
			pr_err("init: write 0x%02x = 0x%02x failed: %d\n",
			       s->reg, s->val, ret);
			return ret;
		}
	}
	pr_info("acodec init is ok!\n");
	return 0;
}

/*
 * The codec is at 0x10 if register 0 there takes a value and reads it back
 * (the original value is put back), otherwise at 0x11.
 */
static int es_try_variant(enum es8310_variant v)
{
	struct i2c_client *c;
	int orig, now;

	c = i2c_new_dummy_device(&es.adap, ES8310_ADDR(v));
	if (IS_ERR(c))
		return PTR_ERR(c);

	orig = i2c_smbus_read_byte_data(c, 0x00);
	if (orig >= 0 && !i2c_smbus_write_byte_data(c, 0x00, 0x03)) {
		now = i2c_smbus_read_byte_data(c, 0x00);
		if (now == 0x03) {
			msleep(10);
			i2c_smbus_write_byte_data(c, 0x00, orig);
			es.codec = c;
			es.variant = v;
			return 0;
		}
	}
	i2c_unregister_device(c);
	return -ENODEV;
}

/* ---- /dev/xm_es8310 ------------------------------------------------------ */

static long xm_es8310_ioctl(struct file *file, unsigned int cmd,
			    unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct xm_es8310_reg r;
	int ret;

	switch (cmd) {
	case XM_ES8310_INIT:
		mutex_lock(&es.lock);
		ret = es_run_init();
		mutex_unlock(&es.lock);
		return ret;

	case XM_ES8310_WRITE_REG:
		if (copy_from_user(&r, uarg, sizeof(r)))
			return -EFAULT;
		mutex_lock(&es.lock);
		ret = es_write(r.reg & 0xff, r.value & 0xff);
		mutex_unlock(&es.lock);
		return ret;

	case XM_ES8310_READ_REG:
		if (copy_from_user(&r, uarg, sizeof(r)))
			return -EFAULT;
		mutex_lock(&es.lock);
		ret = es_read(r.reg & 0xff);
		mutex_unlock(&es.lock);
		if (ret < 0)
			return ret;
		r.value = (r.value & ~0xffu) | (u8)ret;
		return copy_to_user(uarg, &r, sizeof(r)) ? -EFAULT : 0;

	default:
		return -ENOTTY;
	}
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller: the same 12-byte structure, but the AArch32 numbers
 * encode its size (0xc00c4800 / 0x400c4801) where the AArch64 ones encode
 * 8 (the vendor builds'); INIT is the same.
 */
#define XM_ES8310_READ_REG32	_IOWR('H', 0, struct xm_es8310_reg)
#define XM_ES8310_WRITE_REG32	_IOW('H', 1, struct xm_es8310_reg)
static_assert(XM_ES8310_READ_REG32 == 0xc00c4800);
static_assert(XM_ES8310_WRITE_REG32 == 0x400c4801);

static long xm_es8310_compat_ioctl(struct file *file, unsigned int cmd,
				   unsigned long arg)
{
	switch (cmd) {
	case XM_ES8310_READ_REG32:
		cmd = XM_ES8310_READ_REG;
		break;
	case XM_ES8310_WRITE_REG32:
		cmd = XM_ES8310_WRITE_REG;
		break;
	case XM_ES8310_INIT:
		break;
	default:
		return -ENOTTY;
	}
	return xm_es8310_ioctl(file, cmd, (unsigned long)compat_ptr(arg));
}
#endif

static const struct file_operations xm_es8310_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = xm_es8310_ioctl,
	NVT_COMPAT_IOCTL(xm_es8310_compat_ioctl)
	.llseek = no_llseek,
};

static struct miscdevice xm_es8310_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "xm_es8310",
	.fops = &xm_es8310_fops,
};

static int __init es_pin(const char *name, const int *pin, int n)
{
	int gpio;

	if (n == 1) {
		pr_err("%s needs group,num\n", name);
		return -EINVAL;
	}
	gpio = xm_gpio_to_linux(pin[0], pin[1]);
	if (gpio < 0)
		pr_err("%s=%d,%d is not a GPIO\n", name, pin[0], pin[1]);
	return gpio < 0 ? -EINVAL : gpio;
}

static int __init xm_es8310_init(void)
{
	int ret;

	es.scl = es_pin("g_aEs8310SCL", g_aEs8310SCL, g_aEs8310SCL_n);
	es.sda = es_pin("g_aEs8310SDA", g_aEs8310SDA, g_aEs8310SDA_n);
	if (es.scl < 0 || es.sda < 0 || es.scl == es.sda)
		return -EINVAL;
	es.scl_d = gpio_to_desc(es.scl);
	es.sda_d = gpio_to_desc(es.sda);
	if (!es.scl_d || !es.sda_d)
		return -ENODEV;
	mutex_init(&es.lock);
	pr_info("GPIO%d_%d <SCL>, GPIO%d_%d <SDA>\n",
		g_aEs8310SCL[0], g_aEs8310SCL[1],
		g_aEs8310SDA[0], g_aEs8310SDA[1]);

	es.bit.setsda = es_setsda;
	es.bit.setscl = es_setscl;
	es.bit.getsda = es_getsda;
	es.bit.pre_xfer = es_pre_xfer;
	es.bit.post_xfer = es_post_xfer;
	es.bit.udelay = 5;		/* 100 kHz */
	es.bit.timeout = HZ / 10;
	es.adap.owner = THIS_MODULE;
	es.adap.algo_data = &es.bit;
	strscpy(es.adap.name, "xm_es8310 gpio-i2c", sizeof(es.adap.name));
	ret = i2c_bit_add_bus(&es.adap);
	if (ret)
		return ret;

	if (es_try_variant(ES8310_AT_10) && es_try_variant(ES8310_AT_11)) {
		pr_err("no ES8310 answers at 0x10 or 0x11\n");
		ret = -ENODEV;
		goto err_adap;
	}
	pr_info("ES8310 at 0x%02x\n", ES8310_ADDR(es.variant));

	ret = misc_register(&xm_es8310_misc);
	if (ret)
		goto err_codec;
	return 0;

err_codec:
	i2c_unregister_device(es.codec);
err_adap:
	i2c_del_adapter(&es.adap);
	return ret;
}
module_init(xm_es8310_init);

static void __exit xm_es8310_exit(void)
{
	misc_deregister(&xm_es8310_misc);
	i2c_unregister_device(es.codec);
	i2c_del_adapter(&es.adap);
}
module_exit(xm_es8310_exit);

MODULE_DESCRIPTION("ES8310 codec on GPIO I2C of Xiongmai NA51103 boards (XmEs8310 replacement)");
MODULE_LICENSE("GPL");
