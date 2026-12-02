// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_hwcopy: driver for the NA51103 HWCOPY DMA engine
 * (hwcp@f0330000, "nvt,nvt_hwcopy"): linear and 2D (block) memory copy
 * and fill on physical addresses. Used by open_nvt_dmasys
 * (nvtmem_dma_memcpy/memset) and through it by open_log.
 *
 * Each engine has a queue of up to 16 requests; the head is the one in
 * the engine. The done interrupt is acknowledged in hard IRQ context and
 * the IRQ thread completes the head (callback or waiter) and starts the
 * next one. Callers pass physical addresses; cache maintenance is theirs.
 */
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include "hwcopy_logic.h"

static int hwcopy_debug_level = 2;
module_param(hwcopy_debug_level, int, 0644);
MODULE_PARM_DESC(hwcopy_debug_level, "Debug message level");

#define hwcp_err(fmt, ...) do { \
	if (hwcopy_debug_level >= 1) \
		pr_err("hwcopy: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define hwcp_dbg(fmt, ...) do { \
	if (hwcopy_debug_level >= 5) \
		pr_info("hwcopy: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

/* a sync caller gives up after this long; the engine needs ~10 ms per 32 MiB */
#define HWCP_SYNC_TIMEOUT	msecs_to_jiffies(2000)

struct hwcp_slot {
	struct hwcp_job job;
	struct hwcopy_request *req;		/* caller's, for the callback info */
	INT32 (*callback)(VOID *info, VOID *user);
	struct completion *done;		/* sync caller, or NULL */
	INT32 *status;				/* sync caller's result */
	struct hwcopy_cb_info info;
};

struct hwcp_engine {
	struct device *dev;
	u32 id;
	void __iomem *base;
	int irq;
	struct clk *clk;

	struct mutex open_lock;			/* open count, clock */
	int open_count;
	bool clk_on;

	spinlock_t lock;			/* queue, registers */
	struct hwcp_slot q[HWCP_QUEUE_LEN];
	unsigned int head, count;
	bool done_pending;			/* set by hard IRQ, for the thread */

	struct proc_dir_entry *proc_dir;
};

static struct hwcp_engine *engines[HWCOPY_ID_MAX];
static DEFINE_MUTEX(engines_lock);

static u32 hwcp_rd(struct hwcp_engine *e, u32 off)
{
	return readl(e->base + off);
}

static void hwcp_wr(struct hwcp_engine *e, u32 off, u32 val)
{
	hwcp_dbg("id %u [0x%02x] = 0x%08x\n", e->id, off, val);
	writel(val, e->base + off);
}

/* program and start the head of the queue; lock held */
static void hwcp_start_head(struct hwcp_engine *e)
{
	struct hwcp_write w[HWCP_MAX_WRITES];
	int i, n;

	n = hwcp_program(&e->q[e->head].job, hwcp_rd(e, HWCP_CTRL), w);
	for (i = 0; i < n; i++)
		hwcp_wr(e, w[i].off, w[i].val);
}

/* take the head off the queue, start the next one; lock held */
static struct hwcp_slot hwcp_pop_head(struct hwcp_engine *e)
{
	struct hwcp_slot s = e->q[e->head];

	e->head = (e->head + 1) % HWCP_QUEUE_LEN;
	e->count--;
	if (e->count)
		hwcp_start_head(e);
	return s;
}

static void hwcp_finish(struct hwcp_engine *e, struct hwcp_slot *s, INT32 status)
{
	if (s->done) {
		*s->status = status;
		complete(s->done);
	} else if (s->callback) {
		s->info.id = e->id;
		s->info.status = status;
		s->info.request = s->req;
		s->callback(&s->info, NULL);
	}
}

static irqreturn_t hwcp_isr(int irq, void *data)
{
	struct hwcp_engine *e = data;
	u32 sts;

	spin_lock(&e->lock);
	sts = hwcp_rd(e, HWCP_INTSTS);
	if (!sts) {
		spin_unlock(&e->lock);
		return IRQ_NONE;
	}
	hwcp_wr(e, HWCP_INTSTS, sts | HWCP_INT_DONE);
	e->done_pending = true;
	spin_unlock(&e->lock);
	return IRQ_WAKE_THREAD;
}

static irqreturn_t hwcp_thread(int irq, void *data)
{
	struct hwcp_engine *e = data;
	struct hwcp_slot s;
	unsigned long flags;

	spin_lock_irqsave(&e->lock, flags);
	if (!e->done_pending || !e->count) {
		if (e->done_pending)
			hwcp_err("id %u: done with an empty queue\n", e->id);
		e->done_pending = false;
		spin_unlock_irqrestore(&e->lock, flags);
		return IRQ_HANDLED;
	}
	e->done_pending = false;
	s = hwcp_pop_head(e);
	spin_unlock_irqrestore(&e->lock, flags);

	hwcp_finish(e, &s, E_OK);
	return IRQ_HANDLED;
}

static struct hwcp_engine *hwcp_get(UINT32 id)
{
	if (id >= HWCOPY_ID_MAX)
		return NULL;
	return READ_ONCE(engines[id]);
}

INT32 kdrv_hwcopy_open(UINT32 id)
{
	struct hwcp_engine *e = hwcp_get(id);
	unsigned long flags;
	int ret = 0;

	if (!e) {
		hwcp_err("id %u: no engine\n", id);
		return -1;
	}
	mutex_lock(&e->open_lock);
	if (e->open_count++ == 0) {
		if (e->clk && !e->clk_on) {
			ret = clk_enable(e->clk);
			if (ret) {
				hwcp_err("id %u: clock enable failed (%d)\n", id, ret);
				e->open_count--;
				goto out;
			}
			e->clk_on = true;
		}
		spin_lock_irqsave(&e->lock, flags);
		hwcp_wr(e, HWCP_INTSTS, HWCP_INT_DONE);
		hwcp_wr(e, HWCP_INTEN, 1);
		hwcp_wr(e, HWCP_CTRL, hwcp_rd(e, HWCP_CTRL) & ~HWCP_CTRL_BIT6);
		spin_unlock_irqrestore(&e->lock, flags);
	}
out:
	mutex_unlock(&e->open_lock);
	return ret ? -1 : 0;
}
EXPORT_SYMBOL(kdrv_hwcopy_open);

INT32 kdrv_hwcopy_close(UINT32 id)
{
	struct hwcp_engine *e = hwcp_get(id);

	if (!e)
		return -1;
	mutex_lock(&e->open_lock);
	if (e->open_count && --e->open_count == 0 && e->clk_on) {
		/* the vendor leaves the queue alone too; requests still pending finish */
		if (!READ_ONCE(e->count)) {
			clk_disable(e->clk);
			e->clk_on = false;
		}
	}
	mutex_unlock(&e->open_lock);
	return 0;
}
EXPORT_SYMBOL(kdrv_hwcopy_close);

/*
 * Drop a sync request that timed out. False if it is no longer queued, or
 * is the head and its done interrupt is already pending: either way the IRQ
 * thread is about to complete it.
 */
static bool hwcp_abandon(struct hwcp_engine *e, struct completion *done)
{
	unsigned long flags;
	unsigned int i;
	bool found = false;

	spin_lock_irqsave(&e->lock, flags);
	for (i = 0; i < e->count; i++) {
		struct hwcp_slot *s = &e->q[(e->head + i) % HWCP_QUEUE_LEN];

		if (s->done != done)
			continue;
		if (i == 0) {
			/* finished, the thread has not run yet: let it complete this one */
			if (e->done_pending)
				break;
			/* stuck in the engine: give up on it and go on */
			hwcp_wr(e, HWCP_INTSTS, HWCP_INT_DONE);
			hwcp_pop_head(e);
		} else {
			s->done = NULL;	/* runs later, nobody waits */
			s->callback = NULL;
		}
		found = true;
		break;
	}
	spin_unlock_irqrestore(&e->lock, flags);
	return found;
}

INT32 kdrv_hwcopy_trigger(UINT32 id, struct hwcopy_request *p_request,
			  KDRV_CALLBACK_FUNC *p_cb_func)
{
	struct hwcp_engine *e = hwcp_get(id);
	DECLARE_COMPLETION_ONSTACK(done);
	bool sync = !p_cb_func || !p_cb_func->callback;
	struct hwcp_slot *s;
	unsigned long flags;
	INT32 status = E_OK;
	int ret;

	if (!e) {
		hwcp_err("id %u: no engine\n", id);
		return E_NOSPT;
	}
	spin_lock_irqsave(&e->lock, flags);
	if (e->count == HWCP_QUEUE_LEN) {
		spin_unlock_irqrestore(&e->lock, flags);
		hwcp_err("id %u: queue full\n", id);
		return E_SYS;
	}
	s = &e->q[(e->head + e->count) % HWCP_QUEUE_LEN];
	ret = hwcp_job_from_request(&s->job, p_request);
	if (ret) {
		spin_unlock_irqrestore(&e->lock, flags);
		hwcp_err("id %u: bad request (%d)\n", id, ret);
		return ret;
	}
	s->req = p_request;
	s->callback = sync ? NULL : p_cb_func->callback;
	s->done = sync ? &done : NULL;
	s->status = sync ? &status : NULL;
	if (e->count++ == 0)
		hwcp_start_head(e);
	spin_unlock_irqrestore(&e->lock, flags);

	if (!sync)
		return E_OK;
	if (!wait_for_completion_timeout(&done, HWCP_SYNC_TIMEOUT)) {
		if (hwcp_abandon(e, &done)) {
			hwcp_err("id %u: timeout\n", id);
			return E_TMOUT;
		}
		/* finished meanwhile: done and status are about to be written */
		wait_for_completion(&done);
	}
	return status;
}
EXPORT_SYMBOL(kdrv_hwcopy_trigger);

/* /proc/kdrv_hwcopy[_epN]/{cmd,help} */

static int hwcp_help_show(struct seq_file *m, void *v)
{
	seq_puts(m, "=====================================================================\n");
	seq_puts(m, " echo r reg <offset> > cmd          read a register (kernel log)\n");
	seq_puts(m, " echo w reg <offset> <value> > cmd  write a register\n");
	seq_puts(m, "=====================================================================\n");
	return 0;
}

static int hwcp_help_open(struct inode *inode, struct file *file)
{
	return single_open(file, hwcp_help_show, NULL);
}

static const struct proc_ops hwcp_help_ops = {
	.proc_open = hwcp_help_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int hwcp_cmd_show(struct seq_file *m, void *v)
{
	return 0;
}

static int hwcp_cmd_open(struct inode *inode, struct file *file)
{
	return single_open(file, hwcp_cmd_show, PDE_DATA(inode));
}

static ssize_t hwcp_cmd_write(struct file *file, const char __user *ubuf,
			      size_t count, loff_t *ppos)
{
	struct hwcp_engine *e = PDE_DATA(file_inode(file));
	char buf[64], *p = buf, *argv[4] = { NULL };
	unsigned long off, val;
	unsigned long flags;
	int argc = 0;

	if (count >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, count))
		return -EFAULT;
	buf[count] = '\0';
	while (argc < ARRAY_SIZE(argv)) {
		char *t = strsep(&p, " \t\n");

		if (!t)
			break;
		if (*t)
			argv[argc++] = t;
	}
	if (argc == 3 && !strcmp(argv[0], "r") && !strcmp(argv[1], "reg")) {
		if (kstrtoul(argv[2], 0, &off) || off > 0xfc || (off & 3))
			return -EINVAL;
		pr_info("hwcopy%u: [0x%02lx] = 0x%08x\n", e->id, off, hwcp_rd(e, off));
		return count;
	}
	if (argc == 4 && !strcmp(argv[0], "w") && !strcmp(argv[1], "reg")) {
		if (kstrtoul(argv[2], 0, &off) || off > 0xfc || (off & 3) ||
		    kstrtoul(argv[3], 0, &val))
			return -EINVAL;
		spin_lock_irqsave(&e->lock, flags);
		hwcp_wr(e, off, val);
		spin_unlock_irqrestore(&e->lock, flags);
		return count;
	}
	hwcp_err("unknown command\n");
	return -EINVAL;
}

static const struct proc_ops hwcp_cmd_ops = {
	.proc_open = hwcp_cmd_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_write = hwcp_cmd_write,
	.proc_release = single_release,
};

static int hwcp_proc_init(struct hwcp_engine *e)
{
	char name[32];

	if (e->id == 0)
		strscpy(name, "kdrv_hwcopy", sizeof(name));
	else
		snprintf(name, sizeof(name), "kdrv_hwcopy_ep%u", e->id - 1);
	e->proc_dir = proc_mkdir(name, NULL);
	if (!e->proc_dir)
		return -ENOMEM;
	if (!proc_create_data("cmd", 0644, e->proc_dir, &hwcp_cmd_ops, e) ||
	    !proc_create("help", 0444, e->proc_dir, &hwcp_help_ops)) {
		proc_remove(e->proc_dir);
		return -ENOMEM;
	}
	return 0;
}

static int hwcp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct hwcp_engine *e;
	struct clk *pll2;
	u32 id = 0;
	int ret;

	of_property_read_u32(dev->of_node, "device-id", &id);
	if (id >= HWCOPY_ID_MAX) {
		dev_err(dev, "device-id %u out of range\n", id);
		return -EINVAL;
	}
	e = devm_kzalloc(dev, sizeof(*e), GFP_KERNEL);
	if (!e)
		return -ENOMEM;
	e->dev = dev;
	e->id = id;
	mutex_init(&e->open_lock);
	spin_lock_init(&e->lock);

	e->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(e->base))
		return PTR_ERR(e->base);
	e->irq = platform_get_irq(pdev, 0);
	if (e->irq < 0)
		return e->irq;

	/* the vendor looks the clock up by device name ("f0330000.hwcp") */
	e->clk = devm_clk_get(dev, NULL);
	if (IS_ERR(e->clk))
		e->clk = devm_clk_get(dev, dev_name(dev));
	if (IS_ERR(e->clk)) {
		dev_warn(dev, "no clock, assuming it is on\n");
		e->clk = NULL;
	} else {
		/* vendor: clock source PLL2 (the board DT says 400 MHz) */
		pll2 = clk_get(NULL, "pll2");
		if (!IS_ERR(pll2)) {
			if (clk_set_parent(e->clk, pll2))
				dev_warn(dev, "cannot set the clock source to pll2\n");
			clk_put(pll2);
		}
		ret = clk_prepare(e->clk);
		if (ret)
			return ret;
	}

	ret = devm_request_threaded_irq(dev, e->irq, hwcp_isr, hwcp_thread,
					0, id ? "HWCOPY_EP_INT" : "HWCOPY_INT", e);
	if (ret)
		goto err_clk;
	ret = hwcp_proc_init(e);
	if (ret)
		goto err_clk;

	mutex_lock(&engines_lock);
	if (engines[id]) {
		mutex_unlock(&engines_lock);
		dev_err(dev, "engine %u already registered\n", id);
		ret = -EBUSY;
		goto err_proc;
	}
	WRITE_ONCE(engines[id], e);
	mutex_unlock(&engines_lock);
	platform_set_drvdata(pdev, e);
	dev_info(dev, "HWCOPY engine %u, irq %d\n", id, e->irq);
	return 0;

err_proc:
	proc_remove(e->proc_dir);
err_clk:
	if (e->clk)
		clk_unprepare(e->clk);
	return ret;
}

static int hwcp_remove(struct platform_device *pdev)
{
	struct hwcp_engine *e = platform_get_drvdata(pdev);

	mutex_lock(&engines_lock);
	WRITE_ONCE(engines[e->id], NULL);
	mutex_unlock(&engines_lock);
	proc_remove(e->proc_dir);
	hwcp_wr(e, HWCP_INTEN, 0);
	devm_free_irq(&pdev->dev, e->irq, e);
	if (e->clk) {
		if (e->clk_on)
			clk_disable(e->clk);
		clk_unprepare(e->clk);
	}
	return 0;
}

static const struct of_device_id hwcp_of_match[] = {
	{ .compatible = "nvt,nvt_hwcopy" },
	{ }
};
MODULE_DEVICE_TABLE(of, hwcp_of_match);

static struct platform_driver hwcp_driver = {
	.probe = hwcp_probe,
	.remove = hwcp_remove,
	.driver = {
		.name = "nvt_hwcopy",
		.of_match_table = hwcp_of_match,
	},
};
module_platform_driver(hwcp_driver);

MODULE_DESCRIPTION("NA51103 HWCOPY DMA engine (open kdrv_hwcopy)");
MODULE_LICENSE("GPL");
MODULE_VERSION("2.00.007");
