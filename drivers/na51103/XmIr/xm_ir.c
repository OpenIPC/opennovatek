// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmIr: the IR remote receiver of the NA51103 NVRs and its key device
 * /dev/Hi_IR, which Xiongmai's 4.19 kernel has built in (Novatek's nvt_ir
 * "nvt_ir_fr" with Xiongmai's "xm_ir" front end) and OpenIPC's kernel does
 * not. See README.md.
 *
 * The receiver part follows Novatek's GPL-2.0 driver (NS02501 SDK kernel,
 * drivers/media/rc/novatek_ir/nvt_ir.c and nvt_ir_fr.c, Copyright
 * Novatek Microelectronics Corp.): register access, the NEC set-up, the
 * interrupt and the decode work; without rc-core, NEC only, with the
 * parameter values of the vendor's build. The key device is written from
 * the behaviour of the vendor kernel's xm_ir (no source).
 *
 * Locking: ir->reg_lock for the registers (the interrupt and the work),
 * q_lock for the key queue (the work and the readers).
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/sched.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include "xm_ir_logic.h"

/* the vendor build's values (nvt_ir_fr.ir_*) */
static int ir_repeat_is_data = 1;
module_param(ir_repeat_is_data, int, 0644);
MODULE_PARM_DESC(ir_repeat_is_data, "a held key's NEC repeat codes give records too (1, the vendor's)");
static int ir_repeat_delay = 110;
module_param(ir_repeat_delay, int, 0644);
MODULE_PARM_DESC(ir_repeat_delay, "ms from a repeat code to its record (110)");
static int ir_first_delay = 110;
module_param(ir_first_delay, int, 0644);
MODULE_PARM_DESC(ir_first_delay, "ms the receiver stays off after a new key (110)");
/* the delays as used: writable parameters, taken as 0..1000 ms */
#define IR_DELAY_MS(v)	clamp_val(READ_ONCE(v), 0, 1000)
static int ir_data_order;
module_param(ir_data_order, int, 0444);
MODULE_PARM_DESC(ir_data_order, "0 LSB first (the vendor build's), 1 MSB first");
static int ir_debug;
module_param(ir_debug, int, 0644);
MODULE_PARM_DESC(ir_debug, "1: log every interrupt and frame");

struct xm_ir {
	struct device *dev;
	void __iomem *reg;
	struct clk *clk;
	int irq;
	spinlock_t reg_lock;
	u32 data_lo, data_hi;
	bool first;
	struct delayed_work work;
};

/* ---- /dev/Hi_IR ---- */

static DECLARE_WAIT_QUEUE_HEAD(xm_ir_wait);
static DEFINE_SPINLOCK(q_lock);
static struct xm_ir_queue xm_ir_q;
static atomic_t xm_ir_avail = ATOMIC_INIT(1);

static void xm_ir_push(const struct xm_ir_rec *r)
{
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&q_lock, flags);
	ret = xm_ir_q_put(&xm_ir_q, r);
	spin_unlock_irqrestore(&q_lock, flags);
	if (!ret)
		wake_up_interruptible(&xm_ir_wait);
}

/*
 * As the vendor's: CAP_SYS_RAWIO and CAP_SYS_ADMIN, one opener ("Error:
 * device already open." and -EBUSY for a second), an empty queue.
 */
static int xm_ir_open(struct inode *inode, struct file *file)
{
	unsigned long flags;

	if (!capable(CAP_SYS_RAWIO) || !capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!atomic_dec_and_test(&xm_ir_avail)) {
		atomic_inc(&xm_ir_avail);
		pr_err("Error: device already open.\n");
		return -EBUSY;
	}
	spin_lock_irqsave(&q_lock, flags);
	xm_ir_q_reset(&xm_ir_q);
	spin_unlock_irqrestore(&q_lock, flags);
	return 0;
}

static int xm_ir_release(struct inode *inode, struct file *file)
{
	atomic_inc(&xm_ir_avail);
	return 0;
}

/*
 * As many whole records as fit, at once: the vendor's read never waits
 * (0 when the queue is empty; the App select()s first). Unlike it, a
 * record that does not fit stays queued instead of being dropped.
 */
static ssize_t xm_ir_read(struct file *file, char __user *buf, size_t len, loff_t *pos)
{
	struct xm_ir_rec r;
	unsigned long flags;
	size_t done = 0;
	int ret;

	while (len - done >= XM_IR_REC_SIZE) {
		spin_lock_irqsave(&q_lock, flags);
		ret = xm_ir_q_get(&xm_ir_q, &r);
		spin_unlock_irqrestore(&q_lock, flags);
		if (ret)
			break;
		if (copy_to_user(buf + done, &r, XM_IR_REC_SIZE)) {
			pr_err("%s: copy_to_user fail!\n", __func__);
			return done ? done : -EFAULT;
		}
		done += XM_IR_REC_SIZE;
	}
	return done;
}

static __poll_t xm_ir_poll(struct file *file, poll_table *wait)
{
	unsigned long flags;
	int has;

	poll_wait(file, &xm_ir_wait, wait);
	spin_lock_irqsave(&q_lock, flags);
	has = xm_ir_q_has(&xm_ir_q);
	spin_unlock_irqrestore(&q_lock, flags);
	return has ? EPOLLIN | EPOLLRDNORM : 0;
}

static const struct file_operations xm_ir_fops = {
	.owner = THIS_MODULE,
	.open = xm_ir_open,
	.release = xm_ir_release,
	.read = xm_ir_read,
	.poll = xm_ir_poll,
	.llseek = noop_llseek,
};

static struct miscdevice xm_ir_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "Hi_IR",
	.fops = &xm_ir_fops,
};

/* ---- the receiver (after Novatek's nvt_ir_fr.c) ---- */

static u32 ir_rd(struct xm_ir *ir, u32 off)
{
	return readl_relaxed(ir->reg + off);
}

static void ir_wr(struct xm_ir *ir, u32 off, u32 val)
{
	unsigned long flags;

	spin_lock_irqsave(&ir->reg_lock, flags);
	writel_relaxed(val, ir->reg + off);
	spin_unlock_irqrestore(&ir->reg_lock, flags);
}

static void ir_rmw(struct xm_ir *ir, u32 off, u32 mask, u32 val)
{
	unsigned long flags;
	u32 v;

	spin_lock_irqsave(&ir->reg_lock, flags);
	v = readl_relaxed(ir->reg + off);
	writel_relaxed((v & ~mask) | (val & mask), ir->reg + off);
	spin_unlock_irqrestore(&ir->reg_lock, flags);
}

static void ir_enable(struct xm_ir *ir, bool on)
{
	ir_rmw(ir, IR_CTRL, IR_CTRL_EN, on ? IR_CTRL_EN : 0);
}

/*
 * The 32 kHz oscillator ("fix32k") as the receiver's clock, as the
 * vendor's IR_CONFIG_ID_CLK_SRC_SEL (IR_CLK_SRC_OSC); the thresholds are
 * counted in its 31.25 us periods whatever the parent change gives.
 */
static void ir_clock(struct xm_ir *ir)
{
	struct clk *src = clk_get(NULL, "fix32k");

	if (IS_ERR(src)) {
		dev_warn(ir->dev, "clk fix32k not found\n");
		return;
	}
	if (ir->clk && clk_set_parent(ir->clk, src))
		dev_warn(ir->dev, "set parent to clk fix32k failed\n");
	clk_put(src);
}

static void ir_setup_nec(struct xm_ir *ir)
{
	struct xm_ir_regs r;

	ir_rmw(ir, IR_INT_EN, 0x1f, 0);
	ir_enable(ir, false);
	ir_clock(ir);
	xm_ir_nec_regs(&r, XM_IR_CLK_HZ, ir_data_order);
	ir_rmw(ir, IR_CTRL, IR_CTRL_NEC_FIELDS, r.ctrl);
	ir_wr(ir, IR_TH0, r.th0);
	ir_wr(ir, IR_TH1, r.th1);
	ir_wr(ir, IR_TH2, r.th2);
	ir_rmw(ir, IR_INT_EN, 0x0f, XM_IR_NEC_INT);
	ir_enable(ir, true);
}

/* a frame (or a repeat code's): its record, then the receiver on again */
static void ir_decode(struct work_struct *work)
{
	struct xm_ir *ir = container_of(to_delayed_work(work), struct xm_ir, work);
	struct xm_ir_rec r;

	xm_ir_nec_record(&r, ir->data_lo);
	if (ir_debug)
		dev_info(ir->dev, "NEC frame 0x%08x (key 0x%02x)\n", ir->data_lo,
			 (ir->data_lo >> 16) & 0xff);
	xm_ir_push(&r);
	if (ir->first) {
		ir->first = false;
		/* the vendor busy-waits (mdelay) here: the receiver stays off as long */
		msleep(IR_DELAY_MS(ir_first_delay));
	}
	ir_enable(ir, true);
}

static irqreturn_t ir_isr(int irq, void *data)
{
	struct xm_ir *ir = data;
	u32 sts = ir_rd(ir, IR_STS) & ir_rd(ir, IR_INT_EN);

	if (!sts)
		return IRQ_NONE;
	ir_wr(ir, IR_STS, sts);
	if (ir_debug)
		dev_info(ir->dev, "interrupt 0x%x\n", sts);
	if (sts & IR_RD) {
		ir->data_lo = ir_rd(ir, IR_DATA_LO);
		ir->data_hi = ir_rd(ir, IR_DATA_HI);
		ir->first = true;
		ir_enable(ir, false);
		mod_delayed_work(system_wq, &ir->work, 0);
	} else if ((sts & IR_REP) && ir_repeat_is_data) {
		ir->data_lo = ir_rd(ir, IR_DATA_LO);
		ir->data_hi = ir_rd(ir, IR_DATA_HI);
		ir_enable(ir, false);
		mod_delayed_work(system_wq, &ir->work,
				 msecs_to_jiffies(IR_DELAY_MS(ir_repeat_delay)));
	}
	return IRQ_HANDLED;
}

static int xm_ir_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct xm_ir *ir;
	int ret;

	ir = devm_kzalloc(dev, sizeof(*ir), GFP_KERNEL);
	if (!ir)
		return -ENOMEM;
	ir->dev = dev;
	spin_lock_init(&ir->reg_lock);
	INIT_DELAYED_WORK(&ir->work, ir_decode);
	ir->reg = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ir->reg)) {
		dev_err(dev, "failed to map registers\n");
		return PTR_ERR(ir->reg);
	}
	ir->clk = devm_clk_get(dev, "remote_clk");
	if (IS_ERR(ir->clk)) {
		/* a clock provider not there yet: probe again later */
		if (PTR_ERR(ir->clk) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		dev_warn(dev, "clk remote_clk not found\n");
		ir->clk = NULL;
	}
	ir->irq = platform_get_irq(pdev, 0);
	if (ir->irq < 0)
		return ir->irq;
	if (ir->clk) {
		ret = clk_prepare_enable(ir->clk);
		if (ret) {
			dev_err(dev, "failed to enable clk\n");
			return ret;
		}
	}
	ir_rmw(ir, IR_INT_EN, 0x1f, 0);
	ir_wr(ir, IR_STS, 0x1f);
	ret = devm_request_irq(dev, ir->irq, ir_isr, 0, "xm_ir", ir);
	if (ret) {
		dev_err(dev, "failed to request irq\n");
		goto err_clk;
	}
	platform_set_drvdata(pdev, ir);
	ir_setup_nec(ir);
	dev_info(dev, "NEC receiver on /dev/Hi_IR\n");
	return 0;
err_clk:
	if (ir->clk)
		clk_disable_unprepare(ir->clk);
	return ret;
}

static int xm_ir_remove(struct platform_device *pdev)
{
	struct xm_ir *ir = platform_get_drvdata(pdev);

	ir_rmw(ir, IR_INT_EN, 0x1f, 0);
	ir_enable(ir, false);
	devm_free_irq(&pdev->dev, ir->irq, ir);
	cancel_delayed_work_sync(&ir->work);
	ir_enable(ir, false);		/* the work may have turned it on */
	if (ir->clk)
		clk_disable_unprepare(ir->clk);
	return 0;
}

static const struct of_device_id xm_ir_of[] = {
	{ .compatible = "nvt,nvt_remote" },
	{ }
};
MODULE_DEVICE_TABLE(of, xm_ir_of);

static struct platform_driver xm_ir_driver = {
	.probe = xm_ir_probe,
	.remove = xm_ir_remove,
	.driver = {
		.name = "xm_ir",
		.of_match_table = xm_ir_of,
	},
};

/*
 * The key device is there with or without the receiver (a tree without
 * the remote node): the App's key thread select()s on it either way.
 */
static int __init xm_ir_init(void)
{
	int ret;

	xm_ir_q_reset(&xm_ir_q);
	ret = misc_register(&xm_ir_misc);
	if (ret) {
		pr_err("@xm_ir_init(), Error: can't register\n");
		return ret;
	}
	ret = platform_driver_register(&xm_ir_driver);
	if (ret)
		misc_deregister(&xm_ir_misc);
	return ret;
}

static void __exit xm_ir_exit(void)
{
	platform_driver_unregister(&xm_ir_driver);
	misc_deregister(&xm_ir_misc);
}

module_init(xm_ir_init);
module_exit(xm_ir_exit);
MODULE_DESCRIPTION("IR remote receiver (NEC) and /dev/Hi_IR of the Xiongmai NA51103 boards");
MODULE_LICENSE("GPL");
