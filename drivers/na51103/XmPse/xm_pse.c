// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmPse: replacement for Xiongmai's XmPse.ko, the 8-port PoE PSE
 * controller of AHB DVR boards with PoE: an IP808AR or a TME7628R at 8-bit
 * I2C address 0xe8 on a GPIO-I2C bus from open_XmGpioI2c (GPIO2_8 SCL,
 * GPIO2_9 SDA by default), reset on GPIO1_3.
 *
 * Load: reset and identify the chip (IP808AR first), configure it, start
 * the monitor thread, create /dev/xm_pse and /proc/pseinfo. The thread
 * walks the 8 ports every ~1.8 s: reads state, voltage, current and
 * temperature, applies power requests from XM_PSE_SET_PORT_POWER, and
 * resets/reconfigures the chip when it stops answering.
 *
 * Locking: pse.io (mutex) covers chip register sequences (the IP808AR has
 * a page bit shared by all users); pse.lock (spinlock) covers the port
 * table, port map and mode that ioctls and /proc read.
 */
#define pr_fmt(fmt) "xm_pse: " fmt

#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>

#include <xm/xm_compat.h>
#include <xm/xm_gpio.h>
#include <xm/xm_gpioi2c.h>
#include <xm/xm_pins.h>
#include <xm/xm_pse.h>

#include "pse_calc.h"

/* Driver "build time" reported by XM_PSE_GET_VERSION (fixed, reproducible). */
#define PSE_DRV_YEAR	2026
#define PSE_DRV_MONTH	12
#define PSE_DRV_DAY	2

#define PSE_ADDR_DEFAULT	0xe8
#define PSE_I2C_DEMUX		0x1a000	/* updis | slow */
#define PSE_RESET_DEMUX		0x19000	/* up | downdis | fast */
#define PSE_REG_MAX_LEN		4096
#define PSE_ERR_LIMIT		8	/* I2C error states before a chip reset */

static int g_aSCL[2] = { 2, 8 };
static int g_aSCL_n;
module_param_array(g_aSCL, int, &g_aSCL_n, 0444);
MODULE_PARM_DESC(g_aSCL, "I2C clock pin as group,num (default 2,8)");

static int g_aSDA[2] = { 2, 9 };
static int g_aSDA_n;
module_param_array(g_aSDA, int, &g_aSDA_n, 0444);
MODULE_PARM_DESC(g_aSDA, "I2C data pin as group,num (default 2,9)");

static int g_aRest[2] = { 1, 3 };
static int g_aRest_n;
module_param_array(g_aRest, int, &g_aRest_n, 0444);
MODULE_PARM_DESC(g_aRest, "chip reset pin as group,num (default 1,3)");

static int g_addr;
module_param(g_addr, int, 0444);
MODULE_PARM_DESC(g_addr, "8-bit I2C address 0x10..0xee, 0 = chip default (0xe8)");

enum pse_chip { PSE_IP808AR, PSE_TME7628R };

struct pse_port {
	u32 cur_on;		/* power state set in the chip */
	u32 req_on;		/* requested by user space */
	u32 state;		/* raw chip/driver state */
	int mc, mv;
	u32 ua;
	u64 uw;
};

static struct {
	enum pse_chip chip;
	u8 addr;
	u32 bus;
	struct mutex io;
	spinlock_t lock;
	struct pse_port port[PSE_PORTS];
	u32 map[PSE_PORTS];
	u32 map_count;
	u32 hw_rev;
	u32 mode;		/* IP808AR system mode */
	atomic_t reset_req;
	unsigned int errors;
	struct task_struct *task;
} pse = {
	.map = { 3, 1, 7, 5, 2, 0, 6, 4 },
	.map_count = PSE_PORTS,
};

/* --- I2C ----------------------------------------------------------------------- */

static int pse_xfer(u8 dev, u8 reg, u8 *data, u32 len, bool read)
{
	struct xm_i2c_msg msg = {
		.addr_bytes = 1,
		.dev_addr = dev,
		.reg_addr_bytes = 1,
		.reg_addr = reg,
		.len = len,
		.data = data,
	};
	struct xm_i2c_rw rw = { .handle = pse.bus, .count = 1, .msgs = &msg };

	return read ? XmGpioI2cApi_read(&rw) : XmGpioI2cApi_write(&rw);
}

static int pse_rd(u8 reg, u8 *val)
{
	return pse_xfer(pse.addr, reg, val, 1, true);
}

static int pse_wr(u8 reg, u8 val)
{
	return pse_xfer(pse.addr, reg, &val, 1, false);
}

static int pse_rd_cb(void *ctx, u8 reg, u8 *val)
{
	return pse_rd(reg, val);
}

/* --- reset ------------------------------------------------------------------------ */

static void pse_chip_reset(void)
{
	struct xm_gpio_request req = {
		.group = g_aRest[0],
		.num = g_aRest[1],
		.demux_ctrl = PSE_RESET_DEMUX,
	};
	int ret;

	strscpy(req.owner, pse.chip == PSE_IP808AR ? "Ip808ar_G_RESET" :
		"Tme7628r_G_RES", sizeof(req.owner));
	ret = XmGpioApi_request(&req, 1);
	if (ret) {
		pr_err("reset pin GPIO%d_%d: %d\n", g_aRest[0], g_aRest[1], ret);
		return;
	}
	XmGpioApi_setDirection(req.handle, 1, 0);
	msleep(100);
	XmGpioApi_write(req.handle, 1);
	msleep(250);
	XmGpioApi_cancelRequest(req.handle);
}

/* --- IP808AR ----------------------------------------------------------------------- */

static int ip808_page(u32 page)
{
	u8 r;
	int ret;

	if (page > 1)
		return -EINVAL;
	ret = pse_rd(IP808_REG_PAGE, &r);
	if (ret || !!(r & IP808_PAGE_BIT) == page)
		return ret;
	r = (r & ~IP808_PAGE_BIT) | (page ? IP808_PAGE_BIT : 0);
	return pse_wr(IP808_REG_PAGE, r);
}

static int ip808_rd16(u32 page, u8 reg, u16 *val)
{
	u8 b[2];
	int ret = ip808_page(page);

	if (!ret)
		ret = pse_xfer(pse.addr, reg, b, 2, true);
	if (!ret)
		*val = b[0] << 8 | b[1];	/* big endian */
	return ret;
}

static int ip808_rev(u32 *rev)
{
	u16 v;
	int ret = ip808_rd16(1, IP808_P1_REV, &v);

	if (!ret)
		*rev = v;
	return ret;
}

static int ip808_set_power(unsigned int p, int on)
{
	u8 r, w;
	int ret = ip808_page(1);

	if (!ret)
		ret = pse_rd(IP808_P1_PORT_CTL(p), &r);
	if (!ret && ip808_port_ctl(r, on, &w))
		ret = pse_wr(IP808_P1_PORT_CTL(p), w);
	return ret;
}

static int ip808_info(void)
{
	u32 rev = 0xffff, mode = IP808_MODE_I2C_ERROR;
	u8 r;

	ip808_rev(&rev);
	if (!ip808_page(1) && !pse_rd(IP808_P1_MODE, &r))
		mode = r >> 6;
	spin_lock_irq(&pse.lock);
	pse.hw_rev = rev;
	pse.mode = mode;
	spin_unlock_irq(&pse.lock);
	pr_info("IP808AR revision 0x%x, system mode %u\n", rev, mode);
	return mode == IP808_MODE_I2C_ERROR || rev == 0xffff ? -EIO : 0;
}

static int ip808_configure(void)
{
	unsigned int p;
	u8 ctl, poll;

	if (pse.mode == IP808_MODE_AUTO)
		return 0;	/* the chip runs the ports by itself */
	if (pse.mode != IP808_MODE_MANUAL) {
		pr_err("abnormal system mode %u, check the scan0/scan1 straps\n",
		       pse.mode);
		return -EIO;
	}

	/* manual mode: enable current/voltage/temperature polling */
	if (!ip808_page(0) && !pse_rd(IP808_P0_IVT_CTL, &ctl) &&
	    !pse_rd(IP808_P0_IVT_POLL, &poll) && !(poll & 0x20)) {
		if (ctl)
			pse_wr(IP808_P0_IVT_CTL, 0);
		if (!pse_wr(IP808_P0_IVT_POLL, poll | 0x20))
			pr_info("IVT polling 0x%02x -> 0x%02x\n", poll,
				poll | 0x20);
	}
	for (p = 0; p < PSE_PORTS; p++)
		ip808_set_power(p, pse.port[p].cur_on);
	return 0;
}

static void ip808_poll(unsigned int p, bool *reconfig)
{
	struct pse_port *pp = &pse.port[p];
	u32 state = pp->state, ua = 0;
	int vmain = 0, vdrop = 0, mc = 0;
	u16 raw;
	u8 r;

	if (!ip808_page(1) && !pse_rd(IP808_P1_STATUS(p), &r))
		state = r & 0x1f;
	if (!ip808_rd16(0, IP808_P0_VMAIN, &raw))
		vmain = ip808_mv(raw);
	if (!ip808_rd16(0, IP808_P0_VDROP(p), &raw))
		vdrop = ip808_mv(raw);
	if (!ip808_rd16(0, IP808_P0_CURRENT(p), &raw))
		ua = ip808_ua(raw);
	if (!ip808_rd16(0, IP808_P0_TEMP(p), &raw))
		mc = ip808_mc(raw);

	if (pp->cur_on) {
		if (state == IP808_STATUS_I2C_ERROR) {
			if (++pse.errors > PSE_ERR_LIMIT)
				atomic_set(&pse.reset_req, 1);
			pr_warn_ratelimited("port %u: state 31 (%u), I2C trouble?\n",
					    p, pse.errors);
		} else if (state == 0) {
			pr_warn_ratelimited("port %u: state 0 although on, reconfiguring\n",
					    p);
			*reconfig = true;
		} else {
			pse.errors = 0;
		}
	}
	if (READ_ONCE(pp->req_on) != pp->cur_on) {
		ip808_set_power(p, pp->req_on);
		pp->cur_on = pp->req_on;
	}

	spin_lock_irq(&pse.lock);
	pp->state = state;
	pp->mv = vmain - vdrop;
	pp->ua = ua;
	pp->mc = mc;
	pp->uw = pse_power_uw(pp->mv, ua);
	spin_unlock_irq(&pse.lock);
}

/* --- TME7628R ---------------------------------------------------------------------- */

static int tme_rd16(u8 reg, u16 *val)
{
	u8 b[2];
	int ret = pse_xfer(pse.addr, reg, b, 2, true);

	if (!ret)
		*val = b[0] | b[1] << 8;	/* little endian */
	return ret;
}

static int tme_wr16(u8 reg, u16 val)
{
	u8 b[2] = { val & 0xff, val >> 8 };

	return pse_xfer(pse.addr, reg, b, 2, false);
}

static int tme_rev(u32 *rev)
{
	u8 r;
	int ret = pse_rd(TME_REG_REV, &r);

	if (!ret)
		*rev = r;
	return ret;
}

static int tme_set_power(unsigned int p, int on)
{
	u16 mode;
	int ret = tme_rd16(TME_REG_MODE, &mode);

	if (!ret)
		ret = tme_wr16(TME_REG_MODE, tme_mode_set(mode, p, on));
	return ret;
}

static int tme_info(void)
{
	u32 rev;
	int ret = tme_rev(&rev);

	if (ret)
		return ret;
	spin_lock_irq(&pse.lock);
	pse.hw_rev = rev;
	spin_unlock_irq(&pse.lock);
	pr_info("TME7628R revision 0x%x\n", rev);
	return 0;
}

/* All ports to auto mode with DC detection, detection and classification. */
static int tme_configure(void)
{
	static const u8 en_regs[] = {
		TME_REG_DC_DETECT_EN, TME_REG_DETECT_EN, TME_REG_CLASS_EN,
	};
	u8 atl, class4, en;
	unsigned int i;
	u16 mode;
	int ret;

	ret = tme_rd16(TME_REG_MODE, &mode);
	if (!ret)
		ret = pse_rd(TME_REG_ATL, &atl);
	if (!ret)
		ret = pse_rd(TME_REG_CLASS4_EN, &class4);
	if (ret)
		return ret;
	pr_info("modes 0x%04x, ATL 0x%02x, class 4+ 0x%02x\n", mode, atl,
		class4);

	if (mode != 0xffff) {
		ret = tme_wr16(TME_REG_MODE, 0xffff);
		if (ret)
			return ret;
	}
	for (i = 0; i < ARRAY_SIZE(en_regs); i++) {
		ret = pse_rd(en_regs[i], &en);
		if (!ret && en != 0xff)
			ret = pse_wr(en_regs[i], 0xff);
		if (ret)
			return ret;
	}
	return 0;
}

static void tme_poll(unsigned int p, u16 modes)
{
	struct pse_port *pp = &pse.port[p];
	u32 state, ua = 0;
	int mv = 0, mc = 0;
	u16 raw;
	u8 r;

	state = tme_port_state(p, tme_mode_get(modes, p), pse_rd_cb, NULL);
	if (!tme_rd16(TME_REG_VOLTAGE(p), &raw))
		mv = tme_mv(raw);
	if (!tme_rd16(TME_REG_CURRENT(p), &raw))
		ua = tme_ua(raw);
	if (!tme_rd16(TME_REG_TEMP(p), &raw))
		mc = tme_mc(raw);

	if (state == TME_STATUS_I2C_ERROR) {
		if (++pse.errors > PSE_ERR_LIMIT)
			atomic_set(&pse.reset_req, 1);
		pr_warn_ratelimited("port %u: I2C error state (%u)\n", p,
				    pse.errors);
	} else if (pp->cur_on) {
		pse.errors = 0;
	}

	if (!pp->cur_on) {
		/* keep it shut down */
		if (state && state != TME_STATUS_I2C_ERROR)
			tme_set_power(p, 0);
	} else if (state == 0) {
		tme_set_power(p, 1);
	} else if (state == 9 || state == 1) {
		/* classification resp. detection got disabled: enable it */
		u8 reg = state == 9 ? TME_REG_CLASS_EN : TME_REG_DETECT_EN;

		if (!pse_rd(reg, &r))
			pse_wr(reg, r | BIT(p));
	}
	if (READ_ONCE(pp->req_on) != pp->cur_on &&
	    state != TME_STATUS_I2C_ERROR) {
		tme_set_power(p, pp->req_on);
		pp->cur_on = pp->req_on;
	}

	spin_lock_irq(&pse.lock);
	pp->state = state;
	pp->mv = mv;
	pp->ua = ua;
	pp->mc = mc;
	pp->uw = pse_power_uw(mv, ua);
	spin_unlock_irq(&pse.lock);
}

/* --- monitor thread ---------------------------------------------------------- */

static int pse_info(void)
{
	return pse.chip == PSE_IP808AR ? ip808_info() : tme_info();
}

static int pse_configure(void)
{
	return pse.chip == PSE_IP808AR ? ip808_configure() : tme_configure();
}

/* Sleep ms; true if the thread is to stop. */
static bool pse_sleep(unsigned int ms)
{
	set_current_state(TASK_INTERRUPTIBLE);
	if (kthread_should_stop()) {
		__set_current_state(TASK_RUNNING);
		return true;
	}
	schedule_timeout(msecs_to_jiffies(ms));
	return kthread_should_stop();
}

static int pse_thread(void *unused)
{
	bool reconfig = false;
	unsigned int p;
	u16 modes;

	while (!kthread_should_stop()) {
		bool reset = atomic_xchg(&pse.reset_req, 0);

		if (reset || reconfig) {
			mutex_lock(&pse.io);
			if (reset) {
				pr_info("resetting the chip\n");
				pse_chip_reset();
				pse.errors = 0;
			}
			reconfig = pse_info() || pse_configure();
			mutex_unlock(&pse.io);
			if (pse_sleep(pse.chip == PSE_IP808AR ? 500 : 1000))
				break;
		}

		modes = 0;
		if (pse.chip == PSE_TME7628R) {
			mutex_lock(&pse.io);
			tme_rd16(TME_REG_MODE, &modes);
			mutex_unlock(&pse.io);
		}
		for (p = 0; p < PSE_PORTS; p++) {
			mutex_lock(&pse.io);
			if (pse.chip == PSE_IP808AR)
				ip808_poll(p, &reconfig);
			else
				tme_poll(p, modes);
			mutex_unlock(&pse.io);
			if (pse_sleep(100))
				return 0;
		}
		if (pse_sleep(1000))
			break;
	}
	return 0;
}

/* --- /proc/pseinfo --------------------------------------------------------------- */

static int pse_proc_show(struct seq_file *m, void *v)
{
	struct pse_port ports[PSE_PORTS];
	u32 map[PSE_PORTS], count, i;
	char line[96];

	spin_lock_irq(&pse.lock);
	memcpy(ports, pse.port, sizeof(ports));
	memcpy(map, pse.map, sizeof(map));
	count = pse.map_count;
	spin_unlock_irq(&pse.lock);

	for (i = 0; i < count; i++) {
		const struct pse_port *pp = &ports[map[i]];
		int cls = pse.chip == PSE_IP808AR ?
			  ip808_status_class(pp->state) :
			  tme_status_class(pp->state);

		pse_format_line(line, sizeof(line), i + 1, cls, pp->state,
				pp->mc, pp->mv, pp->ua, pp->uw);
		seq_puts(m, line);
	}
	return 0;
}

/* --- /dev/xm_pse ----------------------------------------------------------------- */

/* REG_READ / REG_WRITE on a kernel copy of the description (data: user) */
static long pse_reg_core(const struct xm_pse_reg *r, void __user *udata,
			 bool read)
{
	u8 *buf;
	long ret;

	if (!r->len || r->len > PSE_REG_MAX_LEN)
		return -EINVAL;
	if (read) {
		buf = kzalloc(r->len, GFP_KERNEL);
		if (!buf)
			return -ENOMEM;
	} else {
		buf = memdup_user(udata, r->len);
		if (IS_ERR(buf))
			return PTR_ERR(buf);
	}

	mutex_lock(&pse.io);
	ret = pse.chip == PSE_IP808AR ? ip808_page(r->page) : 0;
	if (!ret)
		ret = pse_xfer(r->dev_addr & 0xff, r->reg & 0xff, buf, r->len,
			       read);
	mutex_unlock(&pse.io);

	if (!ret && read && copy_to_user(udata, buf, r->len))
		ret = -EFAULT;
	kfree(buf);
	return ret;
}

static long pse_ioctl_reg(void __user *uarg, bool read)
{
	struct xm_pse_reg r;
	long ret;

	if (copy_from_user(&r, uarg, sizeof(r)))
		return -EFAULT;
	ret = pse_reg_core(&r, (void __user *)r.data, read);
	if (!ret && read && copy_to_user(uarg, &r, sizeof(r)))
		ret = -EFAULT;
	return ret;
}

/* SET_PORT_MAP: count ports at uports (user) */
static long pse_map_core(u32 count, const void __user *uports)
{
	u32 *ports;
	int ret;

	if (!count || count > PSE_PORTS)
		return -EINVAL;
	ports = memdup_user(uports, count * sizeof(*ports));
	if (IS_ERR(ports))
		return PTR_ERR(ports);
	ret = pse_check_port_map(ports, count);
	if (!ret) {
		spin_lock_irq(&pse.lock);
		memset(pse.map, 0, sizeof(pse.map));
		memcpy(pse.map, ports, count * sizeof(*ports));
		pse.map_count = count;
		spin_unlock_irq(&pse.lock);
	} else {
		pr_err("invalid port map\n");
	}
	kfree(ports);
	return ret;
}

static long pse_ioctl_map(void __user *uarg)
{
	struct xm_pse_port_map pm;

	if (copy_from_user(&pm, uarg, sizeof(pm)))
		return -EFAULT;
	return pse_map_core(pm.count, (const void __user *)pm.ports);
}

static long pse_ioctl_power(void __user *uarg)
{
	struct xm_pse_port_power pw;
	long ret = 0;

	if (copy_from_user(&pw, uarg, sizeof(pw)))
		return -EFAULT;
	spin_lock_irq(&pse.lock);
	if (pse.chip == PSE_IP808AR && pse.mode != IP808_MODE_MANUAL)
		ret = -EPERM;	/* auto mode: the chip decides */
	else if (pw.port >= pse.map_count)
		ret = -EINVAL;
	else
		pse.port[pse.map[pw.port]].req_on = !!pw.on;
	spin_unlock_irq(&pse.lock);
	return ret;
}

static long xm_pse_ioctl(struct file *file, unsigned int cmd,
			 unsigned long arg)
{
	void __user *uarg = (void __user *)arg;
	struct xm_pse_version ver = {
		.year = PSE_DRV_YEAR, .month = PSE_DRV_MONTH,
		.day = PSE_DRV_DAY,
	};

	switch (cmd) {
	case XM_PSE_REG_READ:
		return pse_ioctl_reg(uarg, true);
	case XM_PSE_REG_WRITE:
		return pse_ioctl_reg(uarg, false);
	case XM_PSE_SET_PORT_MAP:
		return pse_ioctl_map(uarg);
	case XM_PSE_GET_VERSION:
		spin_lock_irq(&pse.lock);
		ver.hw_rev = pse.hw_rev;
		spin_unlock_irq(&pse.lock);
		return copy_to_user(uarg, &ver, sizeof(ver)) ? -EFAULT : 0;
	case XM_PSE_SET_PORT_POWER:
		return pse_ioctl_power(uarg);
	case XM_PSE_RESET:
		atomic_set(&pse.reset_req, 1);
		return 0;
	default:
		return -ENOTTY;
	}
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller: REG_READ / REG_WRITE / SET_PORT_MAP carry a pointer
 * (AArch32 layouts, xm_compat.h); GET_VERSION, SET_PORT_POWER and RESET
 * are laid out and numbered alike.
 */
static long xm_pse_compat_ioctl(struct file *file, unsigned int cmd,
				unsigned long arg)
{
	void __user *uarg = compat_ptr(arg);
	struct xm_pse_port_map32 pm32;
	struct xm_pse_reg32 r32;
	struct xm_pse_reg r;
	bool read;
	long ret;

	switch (cmd) {
	case XM_IOC32(XM_PSE_REG_READ, struct xm_pse_reg32):
	case XM_IOC32(XM_PSE_REG_WRITE, struct xm_pse_reg32):
		read = _IOC_NR(cmd) == _IOC_NR(XM_PSE_REG_READ);
		if (copy_from_user(&r32, uarg, sizeof(r32)))
			return -EFAULT;
		r.dev_addr = r32.dev_addr;
		r.page = r32.page;
		r.reg = r32.reg;
		r.data = NULL;
		r.len = r32.len;
		r.reserved = r32.reserved;
		ret = pse_reg_core(&r, compat_ptr(r32.data), read);
		if (!ret && read && copy_to_user(uarg, &r32, sizeof(r32)))
			ret = -EFAULT;
		return ret;
	case XM_IOC32(XM_PSE_SET_PORT_MAP, struct xm_pse_port_map32):
		if (copy_from_user(&pm32, uarg, sizeof(pm32)))
			return -EFAULT;
		return pse_map_core(pm32.count, compat_ptr(pm32.ports));
	case XM_PSE_GET_VERSION:
	case XM_PSE_SET_PORT_POWER:
	case XM_PSE_RESET:
		return xm_pse_ioctl(file, cmd, (unsigned long)uarg);
	default:
		return -ENOTTY;
	}
}

static_assert(XM_IOC32(XM_PSE_REG_READ, struct xm_pse_reg32) == 0xc0185000);
static_assert(XM_IOC32(XM_PSE_REG_WRITE, struct xm_pse_reg32) == 0x40185001);
static_assert(XM_IOC32(XM_PSE_SET_PORT_MAP, struct xm_pse_port_map32) == 0x40085002);
#endif

static const struct file_operations xm_pse_fops = {
	.owner = THIS_MODULE,
	.unlocked_ioctl = xm_pse_ioctl,
	NVT_COMPAT_IOCTL(xm_pse_compat_ioctl)
	.llseek = no_llseek,
};

static struct miscdevice xm_pse_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "xm_pse",
	.fops = &xm_pse_fops,
};

/* --- load -------------------------------------------------------------------------- */

static int pse_request_bus(void)
{
	struct xm_gpioi2c_request req = {
		.speed = XM_GPIOI2C_SPEED_STANDARD,
		.scl = { .group = g_aSCL[0], .num = g_aSCL[1],
			 .owner = "Ip808ar_GI2C_SC", .demux_ctrl = PSE_I2C_DEMUX },
		.sda = { .group = g_aSDA[0], .num = g_aSDA[1],
			 .owner = "Ip808ar_GI2C_SD", .demux_ctrl = PSE_I2C_DEMUX },
	};
	int ret = XmGpioI2cApi_request(&req, 1);

	if (ret)
		pr_err("I2C on GPIO%d_%d/GPIO%d_%d: %d\n", g_aSCL[0], g_aSCL[1],
		       g_aSDA[0], g_aSDA[1], ret);
	else
		pse.bus = req.handle;
	return ret;
}

/* Reset each candidate and look for its revision, IP808AR first. */
static int pse_detect(void)
{
	static const struct {
		enum pse_chip chip;
		u32 rev;
		const char *name;
	} chips[] = {
		{ PSE_IP808AR, IP808_REV, "IP808AR" },
		{ PSE_TME7628R, TME_REV, "TME7628R" },
	};
	unsigned int i;
	u32 rev;
	int ret;

	pse.addr = g_addr ? g_addr : PSE_ADDR_DEFAULT;
	for (i = 0; i < ARRAY_SIZE(chips); i++) {
		pse.chip = chips[i].chip;
		pse_chip_reset();
		rev = 0;
		ret = pse.chip == PSE_IP808AR ? ip808_rev(&rev) : tme_rev(&rev);
		if (!ret && rev == chips[i].rev) {
			pr_info("%s at 0x%02x\n", chips[i].name, pse.addr);
			return 0;
		}
	}
	return -ENODEV;
}

static int __init xm_pse_init(void)
{
	unsigned int p;
	int ret;

	if (g_aSCL_n == 1 || g_aSDA_n == 1 || g_aRest_n == 1 ||
	    xm_gpio_to_linux(g_aRest[0], g_aRest[1]) < 0 ||
	    (g_addr && (g_addr < 0x10 || g_addr > 0xee))) {
		pr_err("bad module parameters\n");
		return -EINVAL;
	}
	mutex_init(&pse.io);
	spin_lock_init(&pse.lock);
	atomic_set(&pse.reset_req, 0);
	for (p = 0; p < PSE_PORTS; p++)
		pse.port[p].cur_on = pse.port[p].req_on = 1;

	ret = pse_request_bus();
	if (ret)
		return ret;

	mutex_lock(&pse.io);
	ret = pse_detect();
	if (ret)
		pr_err("no IP808AR or TME7628R found\n");
	else
		ret = pse_info() ?: pse_configure();
	mutex_unlock(&pse.io);
	if (ret)
		goto err_bus;

	pse.task = kthread_run(pse_thread, NULL, pse.chip == PSE_IP808AR ?
			       "Ip808ar_PseTask" : "Tme7628r_PseTask");
	if (IS_ERR(pse.task)) {
		ret = PTR_ERR(pse.task);
		goto err_bus;
	}
	ret = misc_register(&xm_pse_misc);
	if (ret)
		goto err_task;
	if (!proc_create_single("pseinfo", 0444, NULL, pse_proc_show)) {
		ret = -ENOMEM;
		goto err_misc;
	}
	return 0;

err_misc:
	misc_deregister(&xm_pse_misc);
err_task:
	kthread_stop(pse.task);
err_bus:
	XmGpioI2cApi_cancelRequest(pse.bus);
	return ret;
}
module_init(xm_pse_init);

static void __exit xm_pse_exit(void)
{
	remove_proc_entry("pseinfo", NULL);
	misc_deregister(&xm_pse_misc);
	kthread_stop(pse.task);
	XmGpioI2cApi_cancelRequest(pse.bus);
}
module_exit(xm_pse_exit);

MODULE_DESCRIPTION("IP808AR/TME7628R PoE PSE on Xiongmai GPIO-I2C (XmPse replacement)");
MODULE_LICENSE("GPL");
