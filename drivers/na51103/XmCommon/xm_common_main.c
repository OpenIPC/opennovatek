// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmCommon: time, debug and I2C-ioctl helpers shared by the Xiongmai
 * board drivers. Replaces the vendor's XmCommon.ko; the module has no
 * device and no parameters, it only exports symbols.
 */
#include <linux/delay.h>
#include <linux/export.h>
#include <linux/kernel.h>
#include <linux/math64.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/timekeeping.h>
#include <linux/uaccess.h>

#include <xm/xm_common.h>
#include <xm/xm_compat.h>

void XmComm_Time_delayUs(u32 us)
{
	while (us >= 1000) {
		mdelay(1);
		us -= 1000;
	}
	if (us)
		udelay(us);
}
EXPORT_SYMBOL_GPL(XmComm_Time_delayUs);

u64 XmComm_Time_getNowMs(void)
{
	return div_u64(ktime_get_real_ns(), NSEC_PER_MSEC);
}
EXPORT_SYMBOL_GPL(XmComm_Time_getNowMs);

void XmComm_Print_asHex(const char *tag, const void *buf, int size)
{
	const u8 *p = buf;
	char line[16 * 5 + 1];
	int off, i, len;

	pr_info("at %s: size: %d\n", tag ? tag : "", size);
	if (!p)
		return;
	for (off = 0; off < size; off += 16) {
		len = 0;
		for (i = off; i < size && i < off + 16; i++)
			len += scnprintf(line + len, sizeof(line) - len,
					 " 0x%x", p[i]);
		pr_info("#%04d:%s\n", off, line);
	}
}
EXPORT_SYMBOL_GPL(XmComm_Print_asHex);

static void xm_i2c_free_msgs(struct xm_i2c_msg *msgs, u32 count)
{
	u32 i;

	if (!msgs)
		return;
	for (i = 0; i < count; i++)
		kvfree(msgs[i].data);
	kfree(msgs);
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller's xm_i2c_rw and messages (the AArch32 layout, see
 * xm_compat.h) as native ones: the message array is kmalloc'ed, its data
 * pointers stay user pointers.
 */
static struct xm_i2c_msg *xm_i2c_copy_in32(void __user *arg,
					   struct xm_i2c_rw *urw)
{
	struct xm_i2c_msg32 *m32;
	struct xm_i2c_msg *m;
	struct xm_i2c_rw32 rw32;
	u32 i;

	if (copy_from_user(&rw32, arg, sizeof(rw32)))
		return ERR_PTR(-EFAULT);
	if (!rw32.count || rw32.count > XM_I2C_MAX_MSGS || !rw32.msgs)
		return ERR_PTR(-EINVAL);
	urw->handle = rw32.handle;
	urw->count = rw32.count;
	urw->msgs = NULL;

	m32 = memdup_user(compat_ptr(rw32.msgs), rw32.count * sizeof(*m32));
	if (IS_ERR(m32))
		return ERR_CAST(m32);
	m = kcalloc(rw32.count, sizeof(*m), GFP_KERNEL);
	if (!m) {
		kfree(m32);
		return ERR_PTR(-ENOMEM);
	}
	for (i = 0; i < rw32.count; i++) {
		m[i].addr_bytes = m32[i].addr_bytes;
		m[i].dev_addr = m32[i].dev_addr;
		m[i].reg_addr_bytes = m32[i].reg_addr_bytes;
		m[i].reg_addr = m32[i].reg_addr;
		m[i].len = m32[i].len;
		m[i].data = (__u8 __force *)compat_ptr(m32[i].data);
		m[i].delay_us = m32[i].delay_us;
	}
	kfree(m32);
	return m;
}
#endif

/* the caller's xm_i2c_rw and messages; a compat task's in the AArch32 layout */
static struct xm_i2c_msg *xm_i2c_copy_in(void __user *arg,
					 struct xm_i2c_rw *urw)
{
#if NVT_HAVE_COMPAT
	if (in_compat_syscall())
		return xm_i2c_copy_in32(arg, urw);
#endif
	if (copy_from_user(urw, arg, sizeof(*urw)))
		return ERR_PTR(-EFAULT);
	if (!urw->count || urw->count > XM_I2C_MAX_MSGS || !urw->msgs)
		return ERR_PTR(-EINVAL);
	return memdup_user((const void __user *)urw->msgs,
			   urw->count * sizeof(struct xm_i2c_msg));
}

int XmComm_I2C_processReadWrite(void __user *arg, xm_i2c_xfer_fn xfer,
				int is_read)
{
	struct xm_i2c_rw urw, krw;
	struct xm_i2c_msg *umsgs, *kmsgs;
	size_t total = 0;
	u32 i;
	int ret;

	if (!xfer)
		return -EINVAL;
	umsgs = xm_i2c_copy_in(arg, &urw);
	if (IS_ERR(umsgs))
		return PTR_ERR(umsgs);

	kmsgs = kmemdup(umsgs, urw.count * sizeof(*kmsgs), GFP_KERNEL);
	if (!kmsgs) {
		kfree(umsgs);
		return -ENOMEM;
	}
	for (i = 0; i < urw.count; i++)
		kmsgs[i].data = NULL;

	for (i = 0; i < urw.count; i++) {
		u32 len = umsgs[i].len;

		total += len;
		if (len > XM_I2C_MAX_LEN || total > XM_I2C_MAX_LEN) {
			ret = -EINVAL;
			goto out;
		}
		if (!len)
			continue;
		if (!umsgs[i].data) {
			ret = -EINVAL;
			goto out;
		}
		kmsgs[i].data = kvzalloc(len, GFP_KERNEL);
		if (!kmsgs[i].data) {
			ret = -ENOMEM;
			goto out;
		}
		if (!is_read &&
		    copy_from_user(kmsgs[i].data,
				   (const void __user *)umsgs[i].data, len)) {
			ret = -EFAULT;
			goto out;
		}
	}

	krw.handle = urw.handle;
	krw.count = urw.count;
	krw.msgs = kmsgs;
	ret = xfer(&krw);
	if (ret > 0)
		ret = 0;
	if (ret || !is_read)
		goto out;

	for (i = 0; i < urw.count; i++) {
		if (umsgs[i].len &&
		    copy_to_user((void __user *)umsgs[i].data, kmsgs[i].data,
				 umsgs[i].len)) {
			ret = -EFAULT;
			break;
		}
	}
out:
	xm_i2c_free_msgs(kmsgs, urw.count);
	kfree(umsgs);
	return ret;
}
EXPORT_SYMBOL_GPL(XmComm_I2C_processReadWrite);

MODULE_DESCRIPTION("Xiongmai common helpers for NA51103 (open XmCommon)");
MODULE_LICENSE("GPL");
