// SPDX-License-Identifier: GPL-2.0
/*
 * open_gm2d: NA51068's 2D graphics, the GM2D engine ("nvt,gm2d",
 * gm2d@faa00000, SPI 22) and the SSCA scaler ("nvt,ssca", ssca@fd500000,
 * SPI 28), as the vendor's gm2d.ko 1.03.22 serves them.
 *
 * User space (libgm2d) maps a command buffer and the GM2D's registers
 * through /dev/gm2d, writes (register, value) pairs -- GM2D and SSCA
 * registers both, the GM2D's command processor forwards the SSCA's -- and
 * GM2D_START_BLOCK hands the buffer to the engine and sleeps until its
 * interrupt. The kernel side keeps the buffer, the locks the library
 * takes, the clocks and the reset. docs/gm2d.md has the details.
 */
#include <linux/capability.h>
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/semaphore.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include "gm2d_logic.h"

#define GM2D_VERSION	"1.03.22"

/* the AXI bridges the vendor sets up at probe: control word 0x14 */
#define H2X_FE66_BASE	0xFE660000
#define H2X_FE68_BASE	0xFE680000
#define H2X_CTRL_VAL	0x14

#define GM2D_TIMEOUT_MS	3000

static unsigned int nvt_gm2d_debug_level;
module_param(nvt_gm2d_debug_level, uint, 0644);
MODULE_PARM_DESC(nvt_gm2d_debug_level, "Gm2d debug level");
static unsigned int nvt_ssca_debug_level;
module_param(nvt_ssca_debug_level, uint, 0644);
MODULE_PARM_DESC(nvt_ssca_debug_level, "SSCA debug level");

#define gm2d_dbg(bit, fmt, ...) do { \
	if (nvt_gm2d_debug_level & (bit)) \
		pr_info("gm2d: " fmt, ##__VA_ARGS__); \
} while (0)
#define ssca_dbg(bit, fmt, ...) do { \
	if (nvt_ssca_debug_level & (bit)) \
		pr_info("ssca: " fmt, ##__VA_ARGS__); \
} while (0)
#define DBG_IND	1
#define DBG_WRN	2
#define DBG_ERR	4

struct gm2d_dev {
	struct device *dev;
	void __iomem *base;
	phys_addr_t pbase;
	int irq;
	struct clk *clk;
	struct gm2d_shared *shared;	/* GM2D_SHARED_SIZE, coherent */
	dma_addr_t shared_dma;
	struct completion done;
	struct mutex hw_lock;		/* one user list at a time */
	struct semaphore lib_lock[2];	/* GM2D_GET/REL_2D_LIB_LOCK */
	unsigned int last_status;
	struct proc_dir_entry *proc_root;
	/*
	 * Who has the engine (eng_lock): a user list (START_BLOCK, RESET),
	 * a kernel list (gm2d_submit) or, after a kernel list's timeout, the
	 * reset. A user waits for the engine; a kernel list never does.
	 */
	spinlock_t eng_lock;
	int owner;			/* ENG_* */
	wait_queue_head_t eng_wq;
	u32 *klist;			/* GM2D_CWORDS, coherent */
	dma_addr_t klist_dma;
	gm2d_done_fn kdone;
	void *kctx;
	unsigned int kseq;		/* the kernel list the timeout is for */
	unsigned long kdeadline;	/* jiffies: the running kernel list's timeout */
	bool kdead;			/* a reset failed: no more kernel lists */
	struct delayed_work ktimeout;
	unsigned int ksubmits, kbusy, kfail;
};

#define ENG_FREE	0
#define ENG_USER	1
#define ENG_KERNEL	2
#define ENG_KRESET	3

struct ssca_dev {
	struct device *dev;
	void __iomem *base;
	int irq;
	struct clk *clk;
	bool clk_on;
	unsigned int gating_en;
	struct proc_dir_entry *proc_root;
};

/* per open file: the library locks it holds, released at close */
struct gm2d_file {
	bool held[2];
};

static struct gm2d_dev *gm2d;
static struct ssca_dev *ssca;
static DEFINE_MUTEX(gm2d_dev_lock);	/* gm2d / ssca binding vs. users */

/* ---- exports ---- */

int kdrv_gfx2d_get_hw_info(struct gm2d_hw_info *info)
{
	if (!info)
		return -EINVAL;
	gm2d68_gm2d_hw_info(info);
	return 0;
}
EXPORT_SYMBOL(kdrv_gfx2d_get_hw_info);

int kdrv_ssca_get_hw_info(struct gm2d_hw_info *info)
{
	if (!info)
		return -EINVAL;
	gm2d68_ssca_hw_info(info);
	return 0;
}
EXPORT_SYMBOL(kdrv_ssca_get_hw_info);

/* ---- SSCA clock and reset ---- */

/* SSCA_SET_HW_CLK: on, unless the GM2D is busy (it may be feeding it) */
static void ssca_clk_enable(void)
{
	u32 sts;

	if (!ssca || !ssca->clk || ssca->clk_on)
		return;
	sts = gm2d ? readl(gm2d->base + GM2D_STATUS) : 0;
	if (sts) {
		ssca_dbg(DBG_ERR, "clock stays off, GM2D status 0x%08x\n", sts);
		return;
	}
	if (!clk_enable(ssca->clk))
		ssca->clk_on = true;
}

/* SSCA_DIS_HW_CLK: off, unless a job is running */
static void ssca_clk_disable(void)
{
	u32 ctrl;

	if (!ssca || !ssca->clk || !ssca->clk_on)
		return;
	ctrl = readl(ssca->base + SSCA_CTRL);
	if (ctrl) {
		ssca_dbg(DBG_ERR, "clock stays on, SSCA CTRL 0x%08x\n", ctrl);
		return;
	}
	clk_disable(ssca->clk);
	ssca->clk_on = false;
}

/* pulse the reset bit and cycle the clock until CTRL reads 0 */
static int ssca_reset(void)
{
	u32 v;
	int i;

	if (!ssca)
		return 0;
	for (i = 0; i < 10; i++) {
		v = readl(ssca->base + SSCA_RESET);
		writel(v | 1, ssca->base + SSCA_RESET);
		writel(v & ~1u, ssca->base + SSCA_RESET);
		if (!readl(ssca->base + SSCA_CTRL))
			break;
		if (ssca->clk && ssca->clk_on) {
			clk_disable(ssca->clk);
			msleep(10);
			clk_enable(ssca->clk);
		}
	}
	if (i == 10) {
		pr_err("ssca: reset failed\n");
		return -EIO;
	}
	if (ssca->gating_en == 1)
		ssca_clk_disable();
	return 0;
}

/* ---- GM2D ---- */

static void gm2d_dump_list(const u32 *buf, unsigned int words)
{
	unsigned int i;

	pr_info("gm2d: list %u words\n", words);
	for (i = 0; i + 1 < words && i < GM2D_CWORDS; i += 2)
		pr_info("gm2d: %4u 0x%08x 0x%08x\n", i / 2, buf[i], buf[i + 1]);
}

/* cycle the clock until the status reads idle, then reset the SSCA */
static int gm2d_reset_hw(struct gm2d_dev *g)
{
	int i;

	for (i = 0; i < 10; i++) {
		if (g->clk) {
			clk_disable(g->clk);
			msleep(10);
			clk_enable(g->clk);
		}
		if (!readl(g->base + GM2D_STATUS))
			break;
	}
	if (i == 10) {
		pr_err("gm2d: hw reset failed\n");
		return -EIO;
	}
	if (ssca_reset() < 0)
		return -EIO;
	g->shared->hw_running = 0;
	gm2d_dbg(DBG_ERR, "reset finished\n");
	return 0;
}

static irqreturn_t gm2d_isr(int irq, void *data)
{
	struct gm2d_dev *g = data;
	u32 sts = readl(g->base + GM2D_STATUS);

	if (sts)
		gm2d_dbg(DBG_ERR, "interrupt status 0x%x\n", sts);
	writel(GM2D_INT_ACK, g->base + GM2D_INTERRUPT);
	spin_lock(&g->eng_lock);
	if (g->owner == ENG_KERNEL) {
		gm2d_done_fn done = g->kdone;
		void *ctx = g->kctx;

		g->kdone = NULL;
		g->kseq++;		/* its timeout, if it runs, finds nothing */
		g->owner = ENG_FREE;
		if (sts & GM2D_STS_CMD_FILTER_ERR)
			g->kfail++;
		spin_unlock(&g->eng_lock);
		wake_up(&g->eng_wq);
		if (sts & GM2D_STS_CMD_FILTER_ERR)
			pr_err("gm2d: kernel list: command filter error, status 0x%08x\n", sts);
		if (done)
			done(ctx, !(sts & GM2D_STS_CMD_FILTER_ERR));
		return IRQ_HANDLED;
	}
	if (g->owner == ENG_KRESET) {	/* a late interrupt of a list given up */
		spin_unlock(&g->eng_lock);
		return IRQ_HANDLED;
	}
	spin_unlock(&g->eng_lock);
	g->last_status = sts;
	gm2d68_list_done(g->shared);
	complete(&g->done);
	return IRQ_HANDLED;
}

/* ---- the engine between user and kernel lists ---- */

static int gm2d_claim(struct gm2d_dev *g, int who)
{
	unsigned long flags;
	int ok;

	spin_lock_irqsave(&g->eng_lock, flags);
	ok = g->owner == ENG_FREE;
	if (ok)
		g->owner = who;
	spin_unlock_irqrestore(&g->eng_lock, flags);
	return ok;
}

static void gm2d_release_engine(struct gm2d_dev *g)
{
	unsigned long flags;

	spin_lock_irqsave(&g->eng_lock, flags);
	g->owner = ENG_FREE;
	spin_unlock_irqrestore(&g->eng_lock, flags);
	wake_up(&g->eng_wq);
}

/* a user list: wait until no kernel list runs (they are short) */
static void gm2d_user_claim(struct gm2d_dev *g)
{
	wait_event(g->eng_wq, gm2d_claim(g, ENG_USER));
}

static int gm2d_reset_hw(struct gm2d_dev *g);

/* a kernel list without its interrupt: reset the engine, report it failed */
static void gm2d_ktimeout(struct work_struct *w)
{
	struct gm2d_dev *g = container_of(to_delayed_work(w), struct gm2d_dev, ktimeout);
	gm2d_done_fn done;
	unsigned long flags;
	unsigned int seq;
	void *ctx;

	spin_lock_irqsave(&g->eng_lock, flags);
	seq = g->kseq;
	if (g->owner != ENG_KERNEL || !g->kdone) {
		spin_unlock_irqrestore(&g->eng_lock, flags);
		return;
	}
	/*
	 * an earlier list's run of this work, late: the list it was for has
	 * ended and another has started since. Wait for that one's own time.
	 */
	if (time_before(jiffies, g->kdeadline)) {
		mod_delayed_work(system_wq, &g->ktimeout, g->kdeadline - jiffies);
		spin_unlock_irqrestore(&g->eng_lock, flags);
		return;
	}
	done = g->kdone;
	ctx = g->kctx;
	g->kdone = NULL;
	g->kseq++;
	g->owner = ENG_KRESET;
	g->kfail++;
	spin_unlock_irqrestore(&g->eng_lock, flags);
	pr_err("gm2d: kernel list %u timeout, status 0x%08x\n", seq,
	       readl(g->base + GM2D_STATUS));
	if (gm2d_reset_hw(g) < 0) {
		/* the engine did not come back: no kernel list again; the user's lists reset it themselves */
		g->kdead = true;
		pr_err("gm2d: kernel lists off until the module is loaded again\n");
	}
	/* the given-up list's interrupt, if any, handled before another list can take the engine */
	writel(GM2D_INT_ACK, g->base + GM2D_INTERRUPT);
	synchronize_irq(g->irq);
	gm2d_release_engine(g);
	done(ctx, 0);
}

int gm2d_submit(const unsigned int *list, unsigned int words, gm2d_done_fn done, void *ctx)
{
	struct gm2d_dev *g = READ_ONCE(gm2d);
	unsigned long flags;

	if (!g || !list || !done || !words || (words & 1) || words > GM2D_CWORDS)
		return -EINVAL;
	if (READ_ONCE(g->kdead))
		return -EIO;
	spin_lock_irqsave(&g->eng_lock, flags);
	if (g->owner != ENG_FREE) {
		g->kbusy++;
		spin_unlock_irqrestore(&g->eng_lock, flags);
		return -EBUSY;
	}
	g->owner = ENG_KERNEL;
	g->kdone = done;
	g->kctx = ctx;
	g->ksubmits++;
	memcpy(g->klist, list, words * 4);
	wmb();		/* the list before the engine reads it */
	writel(GM2D_INT_ACK, g->base + GM2D_INTERRUPT);
	writel((u32)g->klist_dma, g->base + GM2D_CMDADDR);
	writel(words, g->base + GM2D_CMDSIZE);
	g->kdeadline = jiffies + msecs_to_jiffies(GM2D_KLIST_TIMEOUT_MS);
	mod_delayed_work(system_wq, &g->ktimeout, msecs_to_jiffies(GM2D_KLIST_TIMEOUT_MS));
	spin_unlock_irqrestore(&g->eng_lock, flags);
	return 0;
}
EXPORT_SYMBOL(gm2d_submit);

/*
 * The lists are the caller's register writes, physical addresses
 * included, and the mapping holds the engine's registers: CAP_SYS_RAWIO,
 * as for /dev/mem (and as NA51103's kflow_gfx jobs). libgm2d's users run
 * as root.
 */
static int gm2d_may_dma(void)
{
	if (capable(CAP_SYS_RAWIO))
		return 1;
	gm2d_dbg(DBG_ERR, "lists and the mapping need CAP_SYS_RAWIO (physical addresses)\n");
	return 0;
}

static long gm2d_start_block(struct gm2d_dev *g, unsigned long chip)
{
	unsigned int addr, words;
	long ret;
	int rc;

	if (chip != 0)
		return -EINVAL;
	if (!gm2d_may_dma())
		return -EPERM;
	mutex_lock(&g->hw_lock);
	gm2d_user_claim(g);
	rc = gm2d68_start_prepare(g->shared, (u32)g->shared_dma, &addr, &words);
	if (rc) {
		if (rc == -EINVAL)
			gm2d_dbg(DBG_ERR, "empty command buffer, sw_buf %u\n",
				 g->shared->sw_buffer);
		else
			gm2d_dbg(DBG_ERR, "invalid command size\n");
		gm2d_release_engine(g);
		mutex_unlock(&g->hw_lock);
		return rc;
	}
	if (nvt_gm2d_debug_level & DBG_IND)
		gm2d_dump_list(g->shared->cbuffer[(addr - (u32)g->shared_dma) / 0x2000], words);
	reinit_completion(&g->done);
	g->last_status = 0;
	wmb();		/* the list before the engine reads it */
	writel(GM2D_INT_ACK, g->base + GM2D_INTERRUPT);
	writel(addr, g->base + GM2D_CMDADDR);
	writel(words, g->base + GM2D_CMDSIZE);
	if (!wait_for_completion_timeout(&g->done, msecs_to_jiffies(GM2D_TIMEOUT_MS))) {
		pr_err("gm2d: list timeout, status 0x%08x\n", readl(g->base + GM2D_STATUS));
		gm2d_dump_list(g->shared->cbuffer[(addr - (u32)g->shared_dma) / 0x2000], words);
		gm2d_reset_hw(g);
		ret = -1;
	} else {
		if (g->last_status & GM2D_STS_CMD_FILTER_ERR) {
			pr_err("gm2d: command filter error, status 0x%08x\n", g->last_status);
			gm2d_dump_list(g->shared->cbuffer[(addr - (u32)g->shared_dma) / 0x2000],
				       words);
		}
		ret = 0;
	}
	gm2d_release_engine(g);
	mutex_unlock(&g->hw_lock);
	return ret;
}

static long gm2d_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct gm2d_file *pf = f->private_data;
	struct gm2d_dev *g = gm2d;
	struct gm2d_hw_info info;
	int i;

	if (!g)
		return -ENODEV;
	switch (cmd) {
	case GM2D_CHECK_IDLE:
		if (arg != 0)
			return -EINVAL;
		g->shared->num_waits++;
		return gm2d68_idle(readl(g->base + GM2D_STATUS));
	case GM2D_START_BLOCK:
		return gm2d_start_block(g, arg);
	case GM2D_RESET:
		if (arg != 0)
			return -EINVAL;
		mutex_lock(&g->hw_lock);
		gm2d_user_claim(g);
		i = gm2d_reset_hw(g);
		gm2d_release_engine(g);
		mutex_unlock(&g->hw_lock);
		return i ? -1 : 0;
	case GM2D_PRINT_PHY:
		pr_info("gm2d: 0x%lx\n", arg);
		return 0;
	case GM2D_SET_BILINEAR_BUFFER:
		gm2d_dbg(DBG_IND, "GM2D_SET_BILINEAR_BUFFER is no longer supported\n");
		return 0;
	case GM2D_GET_HW_INFO:
	case SSCA_GET_HW_INFO:
		memset(&info, 0, sizeof(info));
		if (cmd == GM2D_GET_HW_INFO)
			kdrv_gfx2d_get_hw_info(&info);
		else
			kdrv_ssca_get_hw_info(&info);
		if (copy_to_user((void __user *)arg, &info, sizeof(info)))
			return -EFAULT;
		return 0;
	case SSCA_SET_HW_CLK:
		mutex_lock(&gm2d_dev_lock);
		ssca_clk_enable();
		mutex_unlock(&gm2d_dev_lock);
		return 0;
	case SSCA_DIS_HW_CLK:
		mutex_lock(&gm2d_dev_lock);
		ssca_clk_disable();
		mutex_unlock(&gm2d_dev_lock);
		return 0;
	case SSCA_GET_CLK_GATING:
		return ssca && ssca->gating_en == 1;
	case GM2D_GET_2D_LIB_LOCK:
		i = gm2d68_lock_index(arg);
		if (i < 0)
			return -1;
		if (pf->held[i])
			return 0;
		if (down_interruptible(&g->lib_lock[i]))
			return -ERESTARTSYS;
		pf->held[i] = true;
		return 0;
	case GM2D_REL_2D_LIB_LOCK:
		i = gm2d68_lock_index(arg);
		if (i < 0)
			return -1;
		if (pf->held[i]) {
			pf->held[i] = false;
			up(&g->lib_lock[i]);
		}
		return 0;
	default:
		gm2d_dbg(DBG_ERR, "unknown ioctl 0x%x\n", cmd);
		return -EINVAL;
	}
}

static int gm2d_open(struct inode *inode, struct file *f)
{
	struct gm2d_file *pf = kzalloc(sizeof(*pf), GFP_KERNEL);

	if (!pf)
		return -ENOMEM;
	f->private_data = pf;
	return 0;
}

static int gm2d_release(struct inode *inode, struct file *f)
{
	struct gm2d_file *pf = f->private_data;
	int i;

	for (i = 0; i < 2; i++)
		if (pf->held[i] && gm2d)
			up(&gm2d->lib_lock[i]);
	kfree(pf);
	return 0;
}

static int gm2d_mmap(struct file *f, struct vm_area_struct *vma)
{
	struct gm2d_dev *g = gm2d;
	unsigned long len = vma->vm_end - vma->vm_start;

	if (!g || gm2d68_mmap_check(vma->vm_pgoff, len, 1))
		return -EINVAL;
	if (!gm2d_may_dma())
		return -EPERM;
	vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
	vma->vm_flags |= VM_IO | VM_DONTEXPAND | VM_DONTDUMP;
	if (remap_pfn_range(vma, vma->vm_start, g->shared_dma >> PAGE_SHIFT,
			    GM2D_SHARED_SIZE, vma->vm_page_prot))
		return -EAGAIN;
	if (remap_pfn_range(vma, vma->vm_start + GM2D_SHARED_SIZE, g->pbase >> PAGE_SHIFT,
			    GM2D_IO_SIZE, vma->vm_page_prot))
		return -EAGAIN;
	return 0;
}

static const struct file_operations gm2d_fops = {
	.owner = THIS_MODULE,
	.open = gm2d_open,
	.release = gm2d_release,
	.unlocked_ioctl = gm2d_ioctl,
	.mmap = gm2d_mmap,
};

static struct miscdevice gm2d_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "gm2d",
	.fops = &gm2d_fops,
};

/* ---- /proc ---- */

static int gm2d_share_show(struct seq_file *m, void *v)
{
	struct gm2d_shared *sh = gm2d ? gm2d->shared : NULL;

	seq_printf(m, "VER: %s type: %d\n", GM2D_VERSION, 3);
	if (!sh)
		return 0;
	seq_printf(m, "hw_running: %u\n", sh->hw_running);
	seq_printf(m, "sw_buffer_idx: %u\n", sh->sw_buffer);
	seq_printf(m, "sw_ready: %u\n", sh->sw_ready);
	seq_printf(m, "sw_now: 0x%08x\n", sh->sw_now);
	seq_printf(m, "sw_preparing: %u\n", sh->sw_preparing);
	seq_printf(m, "num_starts: %u\n", sh->num_starts);
	seq_printf(m, "num_interrupts: %u\n", sh->num_interrupts);
	seq_printf(m, "num_waits: %u\n", sh->num_waits);
	seq_printf(m, "commandbuf-1: 0x%08x\n", (u32)gm2d->shared_dma);
	seq_printf(m, "commandbuf-2: 0x%08x\n", (u32)gm2d->shared_dma + GM2D_CWORDS * 4);
	seq_printf(m, "kernel lists: %u, engine busy %u, failed %u\n", gm2d->ksubmits,
		   gm2d->kbusy, gm2d->kfail);
	return 0;
}

static int gm2d_share_open(struct inode *inode, struct file *f)
{
	return single_open(f, gm2d_share_show, NULL);
}

static const struct proc_ops gm2d_share_ops = {
	.proc_open = gm2d_share_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int gm2d_dbg_show(struct seq_file *m, void *v)
{
	seq_printf(m, "g_dump_dbg_flag =%u\n", nvt_gm2d_debug_level);
	return 0;
}

static int gm2d_dbg_open(struct inode *inode, struct file *f)
{
	return single_open(f, gm2d_dbg_show, NULL);
}

static ssize_t proc_read_number(const char __user *ubuf, size_t len, long *v)
{
	char buf[16];
	size_t n = min(len, sizeof(buf) - 1);

	if (copy_from_user(buf, ubuf, n))
		return -EFAULT;
	buf[n] = 0;
	*v = gm2d68_parse_uint(buf, n);
	return *v < 0 ? -EINVAL : 0;
}

static ssize_t gm2d_dbg_write(struct file *f, const char __user *ubuf, size_t len,
			      loff_t *off)
{
	long v;
	ssize_t r = proc_read_number(ubuf, len, &v);

	if (r)
		return r;
	nvt_gm2d_debug_level = gm2d68_debug_level(v);
	gm2d_dbg(DBG_ERR, "Change debug level to %u\n", nvt_gm2d_debug_level);
	return len;
}

static const struct proc_ops gm2d_dbg_ops = {
	.proc_open = gm2d_dbg_open,
	.proc_read = seq_read,
	.proc_write = gm2d_dbg_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int ssca_gating_show(struct seq_file *m, void *v)
{
	seq_printf(m, "ssca_auto_gating_en = %u\n", ssca ? ssca->gating_en : 0);
	return 0;
}

static int ssca_gating_open(struct inode *inode, struct file *f)
{
	return single_open(f, ssca_gating_show, NULL);
}

static ssize_t ssca_gating_write(struct file *f, const char __user *ubuf, size_t len,
				 loff_t *off)
{
	long v;
	ssize_t r = proc_read_number(ubuf, len, &v);

	if (r)
		return r;
	if (ssca)
		ssca->gating_en = gm2d68_gating(v);
	return len;
}

static const struct proc_ops ssca_gating_ops = {
	.proc_open = ssca_gating_open,
	.proc_read = seq_read,
	.proc_write = ssca_gating_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ---- platform drivers ---- */

static void h2x_setup(phys_addr_t pa)
{
	void __iomem *p = ioremap(pa, 16);

	if (!p)
		return;
	writel(H2X_CTRL_VAL, p);
	iounmap(p);
}

static int gm2d_probe(struct platform_device *pdev)
{
	struct gm2d_dev *g;
	struct resource *res;
	int ret;

	g = devm_kzalloc(&pdev->dev, sizeof(*g), GFP_KERNEL);
	if (!g)
		return -ENOMEM;
	g->dev = &pdev->dev;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -EINVAL;
	g->pbase = res->start;
	g->base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(g->base))
		return PTR_ERR(g->base);
	g->irq = platform_get_irq(pdev, 0);
	if (g->irq < 0)
		return -EINVAL;
	g->clk = devm_clk_get(&pdev->dev, dev_name(&pdev->dev));
	if (IS_ERR(g->clk)) {
		dev_warn(&pdev->dev, "no clock %s\n", dev_name(&pdev->dev));
		g->clk = NULL;
	} else if (clk_prepare_enable(g->clk)) {
		g->clk = NULL;
	}
	init_completion(&g->done);
	mutex_init(&g->hw_lock);
	spin_lock_init(&g->eng_lock);
	init_waitqueue_head(&g->eng_wq);
	INIT_DELAYED_WORK(&g->ktimeout, gm2d_ktimeout);
	sema_init(&g->lib_lock[0], 1);
	sema_init(&g->lib_lock[1], 1);
	if (!pdev->dev.coherent_dma_mask)
		pdev->dev.coherent_dma_mask = DMA_BIT_MASK(32);
	g->shared = dma_alloc_coherent(&pdev->dev, GM2D_SHARED_SIZE, &g->shared_dma,
				       GFP_KERNEL);
	if (!g->shared) {
		ret = -ENOMEM;
		goto err_clk;
	}
	memset(g->shared, 0, GM2D_SHARED_SIZE);
	g->klist = dma_alloc_coherent(&pdev->dev, GM2D_CWORDS * 4, &g->klist_dma, GFP_KERNEL);
	if (!g->klist) {
		ret = -ENOMEM;
		goto err_buf;
	}
	h2x_setup(H2X_FE66_BASE);
	h2x_setup(H2X_FE68_BASE);
	ret = devm_request_irq(&pdev->dev, g->irq, gm2d_isr, 0, "gm2d", g);
	if (ret)
		goto err_klist;
	g->proc_root = proc_mkdir("gm2d", NULL);
	if (g->proc_root) {
		proc_create("share_buf", 0444, g->proc_root, &gm2d_share_ops);
		proc_create("dm_buf_flag", 0644, g->proc_root, &gm2d_dbg_ops);
	}
	platform_set_drvdata(pdev, g);
	mutex_lock(&gm2d_dev_lock);
	gm2d = g;
	mutex_unlock(&gm2d_dev_lock);
	/* no register is read here, as the vendor's probe reads none */
	dev_info(&pdev->dev, "list buffer 0x%08x, irq %d\n", (u32)g->shared_dma, g->irq);
	return 0;
err_klist:
	dma_free_coherent(&pdev->dev, GM2D_CWORDS * 4, g->klist, g->klist_dma);
err_buf:
	dma_free_coherent(&pdev->dev, GM2D_SHARED_SIZE, g->shared, g->shared_dma);
err_clk:
	if (g->clk)
		clk_disable_unprepare(g->clk);
	return ret;
}

static int gm2d_remove(struct platform_device *pdev)
{
	struct gm2d_dev *g = platform_get_drvdata(pdev);

	mutex_lock(&gm2d_dev_lock);
	gm2d = NULL;
	mutex_unlock(&gm2d_dev_lock);
	devm_free_irq(&pdev->dev, g->irq, g);
	cancel_delayed_work_sync(&g->ktimeout);
	if (g->proc_root)
		proc_remove(g->proc_root);
	dma_free_coherent(&pdev->dev, GM2D_CWORDS * 4, g->klist, g->klist_dma);
	dma_free_coherent(&pdev->dev, GM2D_SHARED_SIZE, g->shared, g->shared_dma);
	if (g->clk)
		clk_disable_unprepare(g->clk);
	return 0;
}

static irqreturn_t ssca_isr(int irq, void *data)
{
	struct ssca_dev *s = data;
	u32 sts = readl(s->base + SSCA_INTSTS);

	ssca_dbg(DBG_IND, "int status 0x%x\n", sts);
	writel(sts, s->base + SSCA_INTSTS);
	return sts ? IRQ_HANDLED : IRQ_NONE;
}

static int ssca_probe(struct platform_device *pdev)
{
	struct ssca_dev *s;
	struct resource *res;
	int ret;

	s = devm_kzalloc(&pdev->dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	s->dev = &pdev->dev;
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	s->base = devm_ioremap_resource(&pdev->dev, res);
	if (IS_ERR(s->base))
		return PTR_ERR(s->base);
	s->irq = platform_get_irq(pdev, 0);
	if (s->irq < 0)
		return -EINVAL;
	/* prepared here, enabled by SSCA_SET_HW_CLK (the vendor's order) */
	s->clk = devm_clk_get(&pdev->dev, dev_name(&pdev->dev));
	if (IS_ERR(s->clk)) {
		dev_warn(&pdev->dev, "no clock %s\n", dev_name(&pdev->dev));
		s->clk = NULL;
	} else if (clk_prepare(s->clk)) {
		s->clk = NULL;
	}
	ret = devm_request_irq(&pdev->dev, s->irq, ssca_isr, 0, "ssca", s);
	if (ret)
		goto err;
	s->proc_root = proc_mkdir("ssca", NULL);
	if (s->proc_root)
		proc_create("gating_en", 0644, s->proc_root, &ssca_gating_ops);
	platform_set_drvdata(pdev, s);
	mutex_lock(&gm2d_dev_lock);
	ssca = s;
	mutex_unlock(&gm2d_dev_lock);
	return 0;
err:
	if (s->clk)
		clk_unprepare(s->clk);
	return ret;
}

static int ssca_remove(struct platform_device *pdev)
{
	struct ssca_dev *s = platform_get_drvdata(pdev);

	/* the registers are read while still mapped (the vendor's oops) */
	mutex_lock(&gm2d_dev_lock);
	ssca_clk_disable();
	if (s->clk && s->clk_on)
		clk_disable(s->clk);
	ssca = NULL;
	mutex_unlock(&gm2d_dev_lock);
	if (s->proc_root)
		proc_remove(s->proc_root);
	devm_free_irq(&pdev->dev, s->irq, s);
	if (s->clk)
		clk_unprepare(s->clk);
	return 0;
}

static const struct of_device_id gm2d_of_match[] = {
	{ .compatible = "nvt,gm2d" },
	{ }
};
MODULE_DEVICE_TABLE(of, gm2d_of_match);

static const struct of_device_id ssca_of_match[] = {
	{ .compatible = "nvt,ssca" },
	{ }
};
MODULE_DEVICE_TABLE(of, ssca_of_match);

/*
 * No sysfs unbind: open files and mappings use the list buffer and the
 * registers unlocked; rmmod waits for them (the fops' owner), an unbind
 * would not.
 */
static struct platform_driver gm2d_driver = {
	.probe = gm2d_probe,
	.remove = gm2d_remove,
	.driver = { .name = "gm2d", .of_match_table = gm2d_of_match,
		    .suppress_bind_attrs = true },
};

static struct platform_driver ssca_driver = {
	.probe = ssca_probe,
	.remove = ssca_remove,
	.driver = { .name = "ssca", .of_match_table = ssca_of_match,
		    .suppress_bind_attrs = true },
};

static int __init gm2d_init(void)
{
	int ret;

	ret = platform_driver_register(&ssca_driver);
	if (ret)
		return ret;
	ret = platform_driver_register(&gm2d_driver);
	if (ret)
		goto err_ssca;
	if (!gm2d) {
		pr_err("gm2d: no nvt,gm2d device\n");
		ret = -ENODEV;
		goto err_gm2d;
	}
	ret = misc_register(&gm2d_misc);
	if (ret)
		goto err_gm2d;
	pr_info("gm2d: open_gm2d %s\n", GM2D_VERSION);
	return 0;
err_gm2d:
	platform_driver_unregister(&gm2d_driver);
err_ssca:
	platform_driver_unregister(&ssca_driver);
	return ret;
}

static void __exit gm2d_exit(void)
{
	misc_deregister(&gm2d_misc);
	platform_driver_unregister(&gm2d_driver);
	platform_driver_unregister(&ssca_driver);
}

module_init(gm2d_init);
module_exit(gm2d_exit);

MODULE_DESCRIPTION("NA51068 GM2D 2D engine and SSCA scaler (open replacement for gm2d.ko)");
MODULE_LICENSE("GPL");
MODULE_VERSION(GM2D_VERSION);
