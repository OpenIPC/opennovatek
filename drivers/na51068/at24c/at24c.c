// SPDX-License-Identifier: GPL-2.0
/*
 * open_at24c: replacement for Xiongmai's NA51068 extdrv/at24c.ko, the board
 * EEPROM (AT24C08 type: 1 KiB, 16-byte pages, block-select bits in the bus
 * address) at 7-bit 0x50 on the SoC's FTIIC010 bus 2. Sofia keeps its
 * encrypted licence/HWID block there and reads it through /dev/at24c16.
 *
 * The node takes the "old type" commands 7..13 of NA51103's XmE2prom, with
 * the same argument structures (include/xm/xm_e2prom.h); the addressing
 * arithmetic is shared (../../na51103/XmE2prom/e2prom_layout.c). NA51068's
 * module has no handle API (the 'E' ioctls) and no exports.
 *
 * At load the vendor wrote 0xd2, 0xd4 to bytes 0 and 1 and refused to load
 * unless byte 1 read back 0xd4; this driver writes them only when missing.
 */
#undef pr_fmt	/* kcompat.h has pulled in printk.h already */
#define pr_fmt(fmt) "at24c: " fmt

#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/i2c.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include <xm/xm_e2prom.h>
#include <xm/xm68_plan.h>
#include "at24c_cmd.h"
#include "../../na51103/XmE2prom/e2prom_layout.h"

static int g_I2C = XM68_EEPROM_BUS;
module_param(g_I2C, int, 0444);
MODULE_PARM_DESC(g_I2C, "I2C bus of the EEPROM (default 2)");

static int g_Addr = XM68_EEPROM_ADDR;
module_param(g_Addr, int, 0444);
MODULE_PARM_DESC(g_Addr, "7-bit address of the EEPROM's first block (default 0x50)");

static unsigned int g_Size = 1024;
module_param(g_Size, uint, 0444);
MODULE_PARM_DESC(g_Size, "EEPROM size in bytes (default 1024, AT24C08; up to 2048)");

static unsigned int g_PageSize = 16;
module_param(g_PageSize, uint, 0444);
MODULE_PARM_DESC(g_PageSize, "write page size (default 16)");

#define E2_WRITE_TIMEOUT_MS	20
#define E2_SIGNATURE0		0xd2
#define E2_SIGNATURE1		0xd4

static struct i2c_adapter *e2_adap;
static DEFINE_MUTEX(e2_lock);

/* 7-bit bus address of byte address addr (block select in the low bits) */
static u16 e2_addr7(u32 addr)
{
	return e2_bus_addr(g_Addr << 1, addr) >> 1;
}

/* read len bytes at addr, which do not cross a 256-byte block */
static int e2_read_block(u32 addr, u8 *buf, u32 len)
{
	u8 word = e2_word_addr(addr);
	struct i2c_msg msg[2] = {
		{ .addr = e2_addr7(addr), .flags = 0, .len = 1, .buf = &word },
		{ .addr = e2_addr7(addr), .flags = I2C_M_RD, .len = len, .buf = buf },
	};
	int ret = i2c_transfer(e2_adap, msg, 2);

	return ret == 2 ? 0 : (ret < 0 ? ret : -EIO);
}

static int e2_read_locked(u32 addr, u8 *buf, u32 len)
{
	while (len) {
		u32 n = min_t(u32, len, 256 - (addr & 0xff));
		int ret = e2_read_block(addr, buf, n);

		if (ret) {
			pr_err_ratelimited("read at 0x%03x: %d\n", addr, ret);
			return ret;
		}
		addr += n;
		buf += n;
		len -= n;
	}
	return 0;
}

/* the part NACKs its address until its write cycle is over */
static int e2_wait_ready(u32 addr)
{
	unsigned long end = jiffies + msecs_to_jiffies(E2_WRITE_TIMEOUT_MS) + 1;
	u8 word = e2_word_addr(addr);
	struct i2c_msg msg = { .addr = e2_addr7(addr), .flags = 0, .len = 1, .buf = &word };

	do {
		usleep_range(1000, 1500);
		if (i2c_transfer(e2_adap, &msg, 1) == 1)
			return 0;
	} while (time_before(jiffies, end));
	return -ETIMEDOUT;
}

static int e2_write_locked(u32 addr, const u8 *data, u32 len)
{
	u8 buf[1 + E2_MAX_PAGE];

	while (len) {
		u32 n = e2_chunk_len(addr, len, g_PageSize);
		struct i2c_msg msg = { .addr = e2_addr7(addr), .flags = 0,
				       .len = n + 1, .buf = buf };
		int ret;

		buf[0] = e2_word_addr(addr);
		memcpy(buf + 1, data, n);
		ret = i2c_transfer(e2_adap, &msg, 1);
		if (ret != 1) {
			pr_err_ratelimited("write at 0x%03x: %d\n", addr, ret);
			return ret < 0 ? ret : -EIO;
		}
		ret = e2_wait_ready(addr);
		if (ret) {
			pr_err_ratelimited("write cycle at 0x%03x: %d\n", addr, ret);
			return ret;
		}
		addr += n;
		data += n;
		len -= n;
	}
	return 0;
}

static int e2_read(u32 addr, u8 *buf, u32 *len)
{
	u32 n;
	int ret = e2_read_len(g_Size, addr, *len, &n);

	if (ret)
		return ret;
	*len = n;
	mutex_lock(&e2_lock);
	ret = n ? e2_read_locked(addr, buf, n) : 0;
	mutex_unlock(&e2_lock);
	return ret;
}

static int e2_write(u32 addr, const u8 *data, u32 len)
{
	int ret = e2_write_check(g_Size, addr, len);

	if (ret)
		return ret;
	mutex_lock(&e2_lock);
	ret = e2_write_locked(addr, data, len);
	mutex_unlock(&e2_lock);
	return ret;
}

/* --- /dev/at24c16 --------------------------------------------------------- */

static long e2_cmd_byte(void __user *uarg, bool read)
{
	struct xm_e2prom_byte b;
	u32 len = 1;
	int ret;

	if (copy_from_user(&b, uarg, sizeof(b)))
		return -EFAULT;
	if (!read)
		return e2_write(b.reg, &b.data, 1);
	ret = e2_read(b.reg, &b.data, &len);
	if (ret)
		return ret;
	return copy_to_user(uarg, &b, sizeof(b)) ? -EFAULT : 0;
}

static long e2_cmd_page(void __user *uarg, bool read)
{
	struct xm_e2prom_page *p;
	long ret;

	p = memdup_user(uarg, sizeof(*p));
	if (IS_ERR(p))
		return PTR_ERR(p);
	ret = at24c_len_ok(p->len, sizeof(p->data)) ? 0 : -EINVAL;
	if (!ret && read)
		ret = e2_read(p->reg, p->data, &p->len);
	else if (!ret)
		ret = e2_write(p->reg, p->data, p->len);
	if (!ret && read && copy_to_user(uarg, p, sizeof(*p)))
		ret = -EFAULT;
	kfree(p);
	return ret;
}

static long e2_cmd_page256(void __user *uarg)
{
	struct xm_e2prom_page256 *p;
	long ret = -EINVAL;

	p = memdup_user(uarg, sizeof(*p));
	if (IS_ERR(p))
		return PTR_ERR(p);
	if (at24c_len_ok(p->len, sizeof(p->data)))
		ret = e2_write(p->reg, p->data, p->len);
	kfree(p);
	return ret;
}

static long e2_cmd_buf(void __user *uarg, bool read)
{
	struct xm_e2prom_buf b;
	void __user *udata;
	u32 len;
	u8 *data;
	long ret;

	if (copy_from_user(&b, uarg, sizeof(b)))
		return -EFAULT;
	if (!at24c_len_ok(b.len, E2_MAX_SIZE))
		return -EINVAL;
	udata = (void __user *)b.data;
	if (read) {
		data = kzalloc(b.len, GFP_KERNEL);
		if (!data)
			return -ENOMEM;
		len = b.len;
		ret = e2_read(b.reg, data, &len);
		/* bytes past the end of the device read as 0 */
		if (!ret && copy_to_user(udata, data, b.len))
			ret = -EFAULT;
	} else {
		data = memdup_user(udata, b.len);
		if (IS_ERR(data))
			return PTR_ERR(data);
		ret = e2_write(b.reg, data, b.len);
	}
	kfree(data);
	return ret;
}

static long e2_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *uarg = (void __user *)arg;

	switch (cmd) {
	case XM_E2PROM_OLD_WRITE_BYTE:
		return e2_cmd_byte(uarg, false);
	case XM_E2PROM_OLD_READ_BYTE:
		return e2_cmd_byte(uarg, true);
	case XM_E2PROM_OLD_WRITE_PAGE:
		return e2_cmd_page(uarg, false);
	case XM_E2PROM_OLD_READ_PAGE:
		return e2_cmd_page(uarg, true);
	case XM_E2PROM_OLD_WRITE_PAGE256:
		return e2_cmd_page256(uarg);
	case XM_E2PROM_OLD_WRITE_BUF:
		return e2_cmd_buf(uarg, false);
	case XM_E2PROM_OLD_READ_BUF:
		return e2_cmd_buf(uarg, true);
	default:
		return -ENOTTY;
	}
}

static const struct file_operations e2_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= e2_ioctl,
	.compat_ioctl	= e2_ioctl,
	.llseek		= no_llseek,
};

static struct miscdevice e2_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= XM_E2PROM_DEV_NAME,
	.fops	= &e2_fops,
};

/* --- load ------------------------------------------------------------------ */

static int e2_probe(void)
{
	static const u8 sig[2] = { E2_SIGNATURE0, E2_SIGNATURE1 };
	u8 v[2] = { 0, 0 };
	u32 len = 2;
	int ret, i;

	ret = e2_read(0, v, &len);
	if (ret)
		return ret;
	if (v[0] == sig[0] && v[1] == sig[1])
		return 0;
	for (i = 0; i < 2; i++) {
		u8 r = 0;

		len = 1;
		ret = e2_write(i, &sig[i], 1);
		if (!ret)
			ret = e2_read(i, &r, &len);
		pr_info("signature byte %d: wrote 0x%02x, read 0x%02x\n", i, sig[i], r);
		if (ret)
			return ret;
		if (r != sig[i])
			return -ENODEV;
	}
	return 0;
}

static int __init e2_init(void)
{
	int ret;

	if (e2_geometry_check(g_Size, g_PageSize) || g_Addr < 0 || g_Addr > 0x7f) {
		pr_err("bad geometry %u/%u or address 0x%x\n", g_Size, g_PageSize, g_Addr);
		return -EINVAL;
	}
	e2_adap = i2c_get_adapter(g_I2C);
	if (!e2_adap) {
		pr_err("no I2C bus %d\n", g_I2C);
		return -ENODEV;
	}
	ret = e2_probe();
	if (ret) {
		pr_err("no EEPROM at i2c-%d 0x%02x (%d)\n", g_I2C, g_Addr, ret);
		/* an address nobody acknowledges is no device, as documented */
		if (ret == -EREMOTEIO || ret == -ENXIO || ret == -EIO)
			ret = -ENODEV;
		goto err;
	}
	ret = misc_register(&e2_misc);
	if (ret)
		goto err;
	pr_info("%u-byte EEPROM at i2c-%d 0x%02x\n", g_Size, g_I2C, g_Addr);
	return 0;
err:
	i2c_put_adapter(e2_adap);
	return ret;
}
module_init(e2_init);

static void __exit e2_exit(void)
{
	misc_deregister(&e2_misc);
	i2c_put_adapter(e2_adap);
}
module_exit(e2_exit);

MODULE_DESCRIPTION("Board EEPROM /dev/at24c16 of Xiongmai NA51068 boards (at24c replacement)");
MODULE_LICENSE("GPL");
