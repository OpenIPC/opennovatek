// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_irdet: NA51068's IR remote receiver (vendor kdrv_irdet.ko).
 *
 * Binds "nvt,nvt_irdet" (irdet@fe540000, SPI 65), creates /dev/nvt_irdet0
 * with the vendor's ioctls (comm/irdet_ioctl.h) and /proc/irdet/{cmd,help}.
 * Xiongmai's App writes "w ch 8" to /proc/irdet/cmd (the input pad), sets a
 * protocol with IRDET_IOC_SET_PROTOCOL and then waits for frames with
 * IRDET_IOC_GET_DATA_WAIT.
 *
 * The receiver latches one frame (or a repeat code) at a time and clears its
 * enable bit when it does; the interrupt handler stores the frame, wakes the
 * waiters and enables it again. Registers: irdet_logic.h.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/of.h>
#include <linux/io.h>
#include <linux/clk.h>
#include <linux/interrupt.h>
#include <linux/completion.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <comm/irdet_ioctl.h>
#include "irdet_logic.h"

#define DRV_NAME	"nvt_irdet"

static int irdet_debug_level = 1;
module_param(irdet_debug_level, int, 0644);
MODULE_PARM_DESC(irdet_debug_level, "Debug message level");

/* the kernel's TOP pinmux interface (plat-na51068/top.h, PIN_FUNC_REMOTE) */
struct irdet_pin_group {
	u32 pin_function;
	u32 config;
};
#define IRDET_PIN_FUNC_REMOTE	7
int nvt_pinmux_update(struct irdet_pin_group *cfg, int count);
int nvt_pinmux_capture(struct irdet_pin_group *cfg, int count);

struct irdet {
	struct device *dev;
	void __iomem *base;
	struct clk *clk;
	int irq;
	spinlock_t lock;		/* registers and the fields below */
	struct mutex cfg_lock;		/* configuration sequences */
	struct completion data_done;
	struct irdet_pattern data;	/* the last frame */
	u32 events;			/* IRDET_INT_* seen */
	u32 repeat_is_data;
	u32 wait_ms;
	u32 input_ch;			/* IRDET_INPUT_CH_NUM until chosen */
	dev_t devt;
	struct cdev cdev;
	struct class *class;
	struct device *cdevice;
	struct proc_dir_entry *proc_root;
};

static struct irdet *irdet_dev;

static u32 rd(struct irdet *d, u32 off)
{
	return readl(d->base + off);
}

static void wr(struct irdet *d, u32 off, u32 v)
{
	writel(v, d->base + off);
}

static void irdet_set_enable(struct irdet *d, bool en)
{
	unsigned long fl;

	spin_lock_irqsave(&d->lock, fl);
	wr(d, IRDET_REG_CTRL, (rd(d, IRDET_REG_CTRL) & ~IRDET_CTRL_EN) | (en ? IRDET_CTRL_EN : 0));
	spin_unlock_irqrestore(&d->lock, fl);
}

static int irdet_set_config(struct irdet *d, u32 id, u32 value)
{
	u32 r[IRDET_NREGS];
	unsigned long fl;
	int off, i;

	spin_lock_irqsave(&d->lock, fl);
	for (i = 0; i < IRDET_NREGS; i++)
		r[i] = rd(d, i * 4);
	off = irdet_apply_config(r, id, value);
	if (off >= 0)
		wr(d, off, r[off / 4]);
	spin_unlock_irqrestore(&d->lock, fl);
	if (off < 0) {
		if (irdet_debug_level)
			dev_warn(d->dev, "config %u = %u not supported\n", id, value);
		return -EINVAL;
	}
	if (id == IRDET_CONFIG_ID_INPUT_CH_SEL)
		d->input_ch = value;
	return 0;
}

static void irdet_set_int_enable(struct irdet *d, u32 mask)
{
	unsigned long fl;

	spin_lock_irqsave(&d->lock, fl);
	wr(d, IRDET_REG_INTEN, rd(d, IRDET_REG_INTEN) | (mask & IRDET_STS_EVENTS));
	spin_unlock_irqrestore(&d->lock, fl);
}

/* the channel the board's pinmux routes to the receiver, if any */
static int irdet_pinmux_ch(struct irdet *d)
{
	struct irdet_pin_group g = { IRDET_PIN_FUNC_REMOTE, 0 };

	if (nvt_pinmux_capture(&g, 1)) {
		dev_warn(d->dev, "get pinmux error\n");
		return -1;
	}
	return irdet_ch_from_pinmux(g.config);
}

static int irdet_set_protocol(struct irdet *d, u32 proto)
{
	u32 id[12], val[12];
	u32 ch = d->input_ch;
	int n, i, ret = 0;

	if (ch >= IRDET_INPUT_CH_NUM) {
		int p = irdet_pinmux_ch(d);

		if (p < 0) {
			dev_warn(d->dev, "pinmux is not set\n");
			return -EINVAL;
		}
		ch = p;
	}
	n = irdet_preset_steps(proto, ch, id, val);
	if (n < 0) {
		dev_warn(d->dev, "unsupported protocol %u\n", proto);
		return -EINVAL;
	}
	mutex_lock(&d->cfg_lock);
	irdet_set_enable(d, false);
	for (i = 0; i < n && !ret; i++)
		ret = irdet_set_config(d, id[i], val[i]);
	irdet_set_int_enable(d, IRDET_INT_ALL);
	irdet_set_enable(d, true);
	mutex_unlock(&d->cfg_lock);
	if (irdet_debug_level >= 2)
		dev_info(d->dev, "%s protocol, input channel %u\n", irdet_presets[proto].name, ch);
	return ret;
}

static int irdet_set_input_ch(struct irdet *d, u32 ch)
{
	struct irdet_pin_group g = { IRDET_PIN_FUNC_REMOTE, 0 };
	int ret;

	if (ch >= IRDET_INPUT_CH_NUM) {
		dev_warn(d->dev, "unsupported input channel %u\n", ch);
		return -EINVAL;
	}
	g.config = 1u << ch;
	if (nvt_pinmux_update(&g, 1)) {
		dev_warn(d->dev, "setup irdet pinmux error\n");
		return -EIO;
	}
	mutex_lock(&d->cfg_lock);
	irdet_set_enable(d, false);
	ret = irdet_set_config(d, IRDET_CONFIG_ID_INPUT_CH_SEL, ch);
	irdet_set_enable(d, true);
	mutex_unlock(&d->cfg_lock);
	return ret;
}

static irqreturn_t irdet_isr(int irq, void *arg)
{
	struct irdet *d = arg;
	u32 sts;

	spin_lock(&d->lock);
	sts = rd(d, IRDET_REG_STS);
	if (!(sts & IRDET_STS_EVENTS)) {
		spin_unlock(&d->lock);
		return IRQ_NONE;
	}
	wr(d, IRDET_REG_STS, sts & IRDET_STS_EVENTS);
	if (sts & IRDET_INT) {
		d->data.low = rd(d, IRDET_REG_DATA_LO);
		d->data.high = rd(d, IRDET_REG_DATA_HI);
	}
	d->events |= sts & IRDET_STS_EVENTS;
	/* the block stops after each frame; listen again */
	wr(d, IRDET_REG_CTRL, rd(d, IRDET_REG_CTRL) | IRDET_CTRL_EN);
	if ((sts & IRDET_INT) || ((sts & IRDET_INT_REPEAT) && d->repeat_is_data))
		complete_all(&d->data_done);
	spin_unlock(&d->lock);
	return IRQ_HANDLED;
}

static void irdet_get_data(struct irdet *d, struct irdet_pattern *p)
{
	unsigned long fl;

	spin_lock_irqsave(&d->lock, fl);
	*p = d->data;
	spin_unlock_irqrestore(&d->lock, fl);
}

/* ---- /dev/nvt_irdet0 ------------------------------------------------------ */

static int irdet_reg_ok(u32 off)
{
	return off <= IRDET_REG_LAST && !(off & 3);
}

static long irdet_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct irdet *d = irdet_dev;
	void __user *up = (void __user *)arg;
	struct irdet_reg_info ri;
	struct irdet_reg_info_list rl;
	struct irdet_config_info ci;
	struct irdet_pattern pat;
	u32 v;
	long t;
	unsigned int i;

	switch (cmd) {
	case IRDET_IOC_START:
	case IRDET_IOC_STOP:
		return 0;
	case IRDET_IOC_READ_REG:
		if (copy_from_user(&ri, up, sizeof(ri)))
			return -EFAULT;
		if (!irdet_reg_ok(ri.addr))
			return -EINVAL;
		ri.value = rd(d, ri.addr);
		return copy_to_user(up, &ri, sizeof(ri)) ? -EFAULT : 0;
	case IRDET_IOC_WRITE_REG:
		if (copy_from_user(&ri, up, sizeof(ri)))
			return -EFAULT;
		if (!irdet_reg_ok(ri.addr))
			return -EINVAL;
		wr(d, ri.addr, ri.value);
		return 0;
	case IRDET_IOC_READ_REG_LIST:
	case IRDET_IOC_WRITE_REG_LIST:
		if (copy_from_user(&rl, up, sizeof(rl)))
			return -EFAULT;
		if (rl.count > IRDET_REG_LIST_NUM)
			return -EINVAL;
		for (i = 0; i < rl.count; i++)
			if (!irdet_reg_ok(rl.list[i].addr))
				return -EINVAL;
		for (i = 0; i < rl.count; i++) {
			if (cmd == IRDET_IOC_READ_REG_LIST)
				rl.list[i].value = rd(d, rl.list[i].addr);
			else
				wr(d, rl.list[i].addr, rl.list[i].value);
		}
		if (cmd == IRDET_IOC_READ_REG_LIST && copy_to_user(up, &rl, sizeof(rl)))
			return -EFAULT;
		return 0;
	case IRDET_IOC_SET_ENABLE:
		if (get_user(v, (u32 __user *)up))
			return -EFAULT;
		irdet_set_enable(d, v);
		return 0;
	case IRDET_IOC_SET_CONFIG:
		if (copy_from_user(&ci, up, sizeof(ci)))
			return -EFAULT;
		return irdet_set_config(d, ci.id, ci.value);
	case IRDET_IOC_SET_INTERRUPT_ENABLE:
		if (get_user(v, (u32 __user *)up))
			return -EFAULT;
		irdet_set_int_enable(d, v);
		return 0;
	case IRDET_IOC_SET_PROTOCOL:
		if (get_user(v, (u32 __user *)up))
			return -EFAULT;
		return irdet_set_protocol(d, v);
	case IRDET_IOC_SET_INPUT_CH:
		if (get_user(v, (u32 __user *)up))
			return -EFAULT;
		return irdet_set_input_ch(d, v);
	case IRDET_IOC_GET_DATA:
		irdet_get_data(d, &pat);
		return copy_to_user(up, &pat, sizeof(pat)) ? -EFAULT : 0;
	case IRDET_IOC_GET_DATA_WAIT:
		reinit_completion(&d->data_done);
		t = wait_for_completion_killable_timeout(&d->data_done,
							 msecs_to_jiffies(d->wait_ms));
		if (t == 0) {
			if (irdet_debug_level >= 2)
				dev_info(d->dev, "data wait timeout, over %u ms\n", d->wait_ms);
			return -ETIME;
		}
		if (t < 0)
			return -EINTR;
		irdet_get_data(d, &pat);
		return copy_to_user(up, &pat, sizeof(pat)) ? -EFAULT : 0;
	case IRDET_IOC_GET_DATA_WAIT_BLOCK:
		reinit_completion(&d->data_done);
		if (wait_for_completion_killable(&d->data_done))
			return -EINTR;
		irdet_get_data(d, &pat);
		return copy_to_user(up, &pat, sizeof(pat)) ? -EFAULT : 0;
	case IRDET_IOC_SET_DATA_WAIT:
		if (get_user(v, (u32 __user *)up))
			return -EFAULT;
		d->wait_ms = v;
		return 0;
	case IRDET_IOC_SET_REPEAT_IS_DATA:
		if (get_user(v, (u32 __user *)up))
			return -EFAULT;
		d->repeat_is_data = v;
		return 0;
	}
	return -ENOTTY;
}

static int irdet_open(struct inode *inode, struct file *f)
{
	return irdet_dev ? 0 : -ENODEV;
}

static int irdet_release(struct inode *inode, struct file *f)
{
	return 0;
}

static const struct file_operations irdet_fops = {
	.owner = THIS_MODULE,
	.open = irdet_open,
	.release = irdet_release,
	.unlocked_ioctl = irdet_ioctl,
	.llseek = no_llseek,
};

/* ---- /proc/irdet ---------------------------------------------------------- */

static int irdet_help_show(struct seq_file *m, void *v)
{
	seq_puts(m,
		 "Enter the following command:\n"
		 "(1) r reg [offset]\n"
		 "(2) w reg [offset] [value]\n"
		 "(3) w rt  [mode]\n"
		 "(4) w ch  [ch]\n"
		 "Note:\n"
		 "[offset] => 0x00 ~ 0x1C\n"
		 "[mode]   => 0: NEC / 1: Sharp / 2: RCA / 3: JVC / 4: RC5 / 5: NRC17\n"
		 "[ch]     => 0 ~ 10 (default 6)\n");
	return 0;
}

static int irdet_cmd_show(struct seq_file *m, void *v)
{
	struct irdet *d = irdet_dev;
	struct irdet_pattern p;

	irdet_get_data(d, &p);
	seq_printf(m, "ctrl 0x%08x sts 0x%08x inten 0x%08x input_ch %u\n",
		   rd(d, IRDET_REG_CTRL), rd(d, IRDET_REG_STS), rd(d, IRDET_REG_INTEN),
		   d->input_ch);
	seq_printf(m, "last data low 0x%08x high 0x%08x events 0x%x\n", p.low, p.high, d->events);
	return 0;
}

static int irdet_help_open(struct inode *inode, struct file *f)
{
	return single_open(f, irdet_help_show, NULL);
}

static int irdet_cmd_open(struct inode *inode, struct file *f)
{
	return single_open(f, irdet_cmd_show, NULL);
}

static ssize_t irdet_cmd_write(struct file *f, const char __user *ubuf, size_t len, loff_t *ppos)
{
	struct irdet *d = irdet_dev;
	struct irdet_cmd c;
	char buf[64];
	int ret = 0;

	if (len >= sizeof(buf)) {
		dev_warn(d->dev, "Command length is too long!\n");
		return -EINVAL;
	}
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = 0;
	c = irdet_parse_cmd(buf);
	switch (c.op) {
	case IRDET_CMD_READ_REG:
		pr_info("irdet: R REG 0x%x = 0x%08x\n", c.a, rd(d, c.a));
		break;
	case IRDET_CMD_WRITE_REG:
		wr(d, c.a, c.b);
		pr_info("irdet: W REG 0x%x to 0x%08x\n", c.a, c.b);
		break;
	case IRDET_CMD_PROTOCOL:
		ret = irdet_set_protocol(d, c.a);
		break;
	case IRDET_CMD_CHANNEL:
		ret = irdet_set_input_ch(d, c.a);
		break;
	default:
		dev_warn(d->dev, "invalid command\n");
		return -EINVAL;
	}
	return ret ? ret : len;
}

static const struct proc_ops irdet_help_ops = {
	.proc_open = irdet_help_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops irdet_cmd_ops = {
	.proc_open = irdet_cmd_open,
	.proc_read = seq_read,
	.proc_write = irdet_cmd_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ---- platform driver ------------------------------------------------------ */

static void irdet_teardown(struct irdet *d)
{
	if (d->proc_root)
		proc_remove(d->proc_root);
	if (d->cdevice)
		device_destroy(d->class, d->devt);
	if (!IS_ERR_OR_NULL(d->class))
		class_destroy(d->class);
	if (d->devt) {
		cdev_del(&d->cdev);
		unregister_chrdev_region(d->devt, 1);
	}
}

static int irdet_probe(struct platform_device *pdev)
{
	struct irdet *d;
	struct resource *res;
	int ret;

	d = devm_kzalloc(&pdev->dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->dev = &pdev->dev;
	spin_lock_init(&d->lock);
	mutex_init(&d->cfg_lock);
	init_completion(&d->data_done);
	d->wait_ms = 5000;
	d->input_ch = IRDET_INPUT_CH_NUM;

	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	d->base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(d->base))
		return PTR_ERR(d->base);
	d->irq = platform_get_irq(pdev, 0);
	if (d->irq < 0)
		return d->irq;
	/* the 12 MHz clock and gate are named after the device: fe540000.irdet */
	d->clk = devm_clk_get(&pdev->dev, dev_name(&pdev->dev));
	if (IS_ERR(d->clk)) {
		dev_warn(&pdev->dev, "no clock %s, assuming it runs\n", dev_name(&pdev->dev));
		d->clk = NULL;
	} else {
		ret = clk_prepare_enable(d->clk);
		if (ret)
			return ret;
	}

	wr(d, IRDET_REG_STS, IRDET_STS_EVENTS);
	ret = devm_request_irq(&pdev->dev, d->irq, irdet_isr, 0, "IRDET_INT", d);
	if (ret)
		goto err_clk;

	ret = alloc_chrdev_region(&d->devt, 0, 1, DRV_NAME);
	if (ret)
		goto err_clk;
	cdev_init(&d->cdev, &irdet_fops);
	d->cdev.owner = THIS_MODULE;
	ret = cdev_add(&d->cdev, d->devt, 1);
	if (ret) {
		unregister_chrdev_region(d->devt, 1);
		d->devt = 0;
		goto err_clk;
	}
	d->class = class_create(THIS_MODULE, DRV_NAME);
	if (IS_ERR(d->class)) {
		ret = PTR_ERR(d->class);
		goto err;
	}
	d->cdevice = device_create(d->class, &pdev->dev, d->devt, NULL, DRV_NAME "%d", 0);
	if (IS_ERR(d->cdevice)) {
		ret = PTR_ERR(d->cdevice);
		d->cdevice = NULL;
		goto err;
	}
	d->proc_root = proc_mkdir("irdet", NULL);
	if (!d->proc_root ||
	    !proc_create("cmd", 0664, d->proc_root, &irdet_cmd_ops) ||
	    !proc_create("help", 0444, d->proc_root, &irdet_help_ops)) {
		ret = -ENOMEM;
		goto err;
	}
	platform_set_drvdata(pdev, d);
	irdet_dev = d;
	irdet_set_enable(d, true);
	dev_info(&pdev->dev, "open kdrv_irdet, irq %d\n", d->irq);
	return 0;

err:
	irdet_teardown(d);
err_clk:
	if (d->clk)
		clk_disable_unprepare(d->clk);
	return ret;
}

static int irdet_remove(struct platform_device *pdev)
{
	struct irdet *d = platform_get_drvdata(pdev);

	irdet_set_enable(d, false);
	wr(d, IRDET_REG_INTEN, 0);
	devm_free_irq(&pdev->dev, d->irq, d);
	irdet_dev = NULL;
	irdet_teardown(d);
	if (d->clk)
		clk_disable_unprepare(d->clk);
	return 0;
}

static const struct of_device_id irdet_of_match[] = {
	{ .compatible = "nvt,nvt_irdet" },
	{ }
};
MODULE_DEVICE_TABLE(of, irdet_of_match);

static struct platform_driver irdet_driver = {
	.probe = irdet_probe,
	.remove = irdet_remove,
	.driver = {
		.name = "kdrv_irdet",
		.of_match_table = irdet_of_match,
	},
};
module_platform_driver(irdet_driver);

MODULE_DESCRIPTION("NA51068 IR receiver (open kdrv_irdet)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.0.2");
