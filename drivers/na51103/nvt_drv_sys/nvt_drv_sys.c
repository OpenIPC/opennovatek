// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_drv_sys: the NA51103 timer block (timer@f0100000,
 * "nvt,nvt_timer"), the microsecond system counter and nvt_jiffies.
 *
 * Timer 0 is the system timer, normally started by the boot loader: free
 * running at 1 MHz up to 0xFFFFFFFF. It is the time base of hwclock_*,
 * get_nvt_jiffies*() and of kwrap's perf marks. Timers 1..15 are handed
 * out by timer_open(); their callbacks run in the IRQ thread.
 *
 * The time functions work before (or without) the platform device: they
 * then read timer 0 through the kernel's nvt_get_time().
 */
#include <linux/kernel.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/jiffies.h>
#include <linux/delay.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/rcupdate.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/soc/nvt/nvt-info.h>
#include <plat/nvt_jiffies.h>
#include <kwrap/error_no.h>
#include <nvt_drv_sys.h>
#include "timer_logic.h"

static int timer_debug_level = 2;
module_param(timer_debug_level, int, 0644);
MODULE_PARM_DESC(timer_debug_level, "Debug message level");

#define tmr_err(fmt, ...) do { \
	if (timer_debug_level >= 1) \
		pr_err("nvt_timer: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

enum tmr_state { TS_CLOSED, TS_PAUSED, TS_RUNNING };

struct tmr_chan {
	enum tmr_state state;
	bool auto_close;
	TIMER_CB cb;
	u32 gen;			/* bumped by every open */
};

static struct {
	void __iomem *base;
	int irq;
	spinlock_t lock;		/* registers, channel table */
	u32 used;			/* opened timers, bit n */
	int last;			/* last id handed out */
	struct tmr_chan ch[TMR_NUM];
	u32 expired;			/* expiries not yet seen by a waiter */
	u32 thread_pending;		/* expiries for the IRQ thread */
	wait_queue_head_t wq;
} tm = {
	.lock = __SPIN_LOCK_UNLOCKED(tm.lock),
	.wq = __WAIT_QUEUE_HEAD_INITIALIZER(tm.wq),
};

static u32 tm_rd(unsigned int off)
{
	return readl(tm.base + off);
}

static void tm_wr(u32 v, unsigned int off)
{
	writel(v, tm.base + off);
}

/* timer 0 count, with or without our mapping */
static u32 sys_count(void)
{
	void __iomem *b;
	u32 v;

	rcu_read_lock();
	b = READ_ONCE(tm.base);
	v = b ? readl(b + TMR_COUNT(TMR_SYS)) : (u32)nvt_get_time();
	rcu_read_unlock();
	return v;
}

static bool id_ok(TIMER_ID id)
{
	return id >= 1 && id < TMR_NUM;
}

/* E_PAR for a bad id, E_SYS if the block is absent or the timer is closed */
static ER check_open(TIMER_ID id)
{
	if (!id_ok(id))
		return E_PAR;
	if (!tm.base || !(READ_ONCE(tm.used) & BIT(id)))
		return E_SYS;
	return E_OK;
}

/*
 * check_open() again under tm.lock: the timer may have been closed (and
 * handed to somebody else) since the unlocked check.
 */
static bool still_open(TIMER_ID id)
{
	lockdep_assert_held(&tm.lock);
	return tm.used & BIT(id);
}

/* the enable bit follows a write after a few timer clocks */
static void wait_en(TIMER_ID id, bool on)
{
	u32 v;

	if (readl_poll_timeout_atomic(tm.base + TMR_CTRL(id), v,
				      !!(v & TMR_CTRL_EN) == on ||
				      (on && (tm_rd(TMR_STS) & BIT(id))), 0, 2000))
		tmr_err("timer %u enable=%d did not settle\n", id, on);
}

static ER do_open(PTIMER_ID p_id, TIMER_CB cb, bool auto_close)
{
	unsigned long fl;
	int id;

	if (!p_id)
		return E_PAR;
	if (!tm.base) {
		*p_id = TIMER_INVALID;
		return E_SYS;
	}
	spin_lock_irqsave(&tm.lock, fl);
	id = tmr_pick(tm.used, &tm.last);
	if (id > 0) {
		tm.used |= BIT(id);
		tm.ch[id].state = TS_PAUSED;
		tm.ch[id].cb = cb;
		tm.ch[id].auto_close = auto_close;
		tm.ch[id].gen++;
		tm.expired &= ~BIT(id);
		tm.thread_pending &= ~BIT(id);
	}
	spin_unlock_irqrestore(&tm.lock, fl);
	if (id < 0) {
		*p_id = TIMER_INVALID;
		return E_SYS;
	}
	*p_id = id;
	return E_OK;
}

ER timer_open(PTIMER_ID p_id, TIMER_CB callback)
{
	return do_open(p_id, callback, false);
}
EXPORT_SYMBOL(timer_open);

ER timer_open_auto_close(PTIMER_ID p_id, TIMER_CB callback)
{
	return do_open(p_id, callback, true);
}
EXPORT_SYMBOL(timer_open_auto_close);

/* tm.lock held, timer open */
static void close_locked(TIMER_ID id)
{
	tm_wr(tm_rd(TMR_CTRL(id)) & ~TMR_CTRL_EN, TMR_CTRL(id));
	tm_wr(tm_rd(TMR_INTEN) & ~BIT(id), TMR_INTEN);
	tm.ch[id].state = TS_CLOSED;
	tm.ch[id].cb = NULL;
	tm.ch[id].auto_close = false;
	tm.used &= ~BIT(id);
	tm.expired &= ~BIT(id);
	tm.thread_pending &= ~BIT(id);
}

ER timer_close(TIMER_ID id)
{
	unsigned long fl;
	ER ret = check_open(id);

	if (ret)
		return ret;
	spin_lock_irqsave(&tm.lock, fl);
	if (still_open(id))
		close_locked(id);
	else
		ret = E_SYS;
	spin_unlock_irqrestore(&tm.lock, fl);
	return ret;
}
EXPORT_SYMBOL(timer_close);

/* tm.lock held */
static void clear_expiry(TIMER_ID id)
{
	tm.expired &= ~BIT(id);
	tm_wr(BIT(id), TMR_STS);
}

ER timer_cfg(TIMER_ID id, UINT32 interval, TIMER_MODE mode, TIMER_STATE state)
{
	unsigned long fl;
	u32 ctrl, v;
	ER ret = check_open(id);

	if (ret)
		return ret;
	if (!interval)
		return E_PAR;

	spin_lock_irqsave(&tm.lock, fl);
	if (!still_open(id)) {
		spin_unlock_irqrestore(&tm.lock, fl);
		return E_SYS;
	}
	ctrl = tm_rd(TMR_CTRL(id));
	if (ctrl & TMR_CTRL_EN) {
		ctrl &= ~TMR_CTRL_EN;
		tm_wr(ctrl, TMR_CTRL(id));
		wait_en(id, false);
	}
	clear_expiry(id);

	v = tm_rd(TMR_INTEN);
	if (mode & TIMER_MODE_ENABLE_INT)
		v |= BIT(id);
	else
		v &= ~BIT(id);
	tm_wr(v, TMR_INTEN);

	v = tm_rd(TMR_CLKCFG);
	v |= (mode & TIMER_MODE_CLKSRC_DIV1) ? TMR_CLKCFG_DIV1_EN : TMR_CLKCFG_DIV0_EN;
	tm_wr(v, TMR_CLKCFG);

	ctrl &= ~(TMR_CTRL_CLK_DIV1 | TMR_CTRL_FREE_RUN | TMR_CTRL_EN);
	if (mode & TIMER_MODE_CLKSRC_DIV1)
		ctrl |= TMR_CTRL_CLK_DIV1;
	if (mode & TIMER_MODE_FREE_RUN)
		ctrl |= TMR_CTRL_FREE_RUN;
	tm_wr(interval, TMR_TARGET(id));
	if (state == TIMER_STATE_PLAY) {
		ctrl |= TMR_CTRL_EN;
		tm.ch[id].state = TS_RUNNING;
	} else {
		tm.ch[id].state = TS_PAUSED;
	}
	tm_wr(ctrl, TMR_CTRL(id));
	if (state == TIMER_STATE_PLAY)
		wait_en(id, true);
	spin_unlock_irqrestore(&tm.lock, fl);
	return E_OK;
}
EXPORT_SYMBOL(timer_cfg);

ER timer_pause_play(TIMER_ID id, TIMER_STATE state)
{
	unsigned long fl;
	ER ret = check_open(id);

	if (ret)
		return ret;
	spin_lock_irqsave(&tm.lock, fl);
	if (!still_open(id)) {
		ret = E_SYS;
	} else if (state == TIMER_STATE_PLAY) {
		if (tm.ch[id].state == TS_PAUSED)
			wait_en(id, false);
		clear_expiry(id);
		tm_wr(tm_rd(TMR_CTRL(id)) | TMR_CTRL_EN, TMR_CTRL(id));
		wait_en(id, true);
		tm.ch[id].state = TS_RUNNING;
	} else {
		tm_wr(tm_rd(TMR_CTRL(id)) & ~TMR_CTRL_EN, TMR_CTRL(id));
		tm.ch[id].state = TS_PAUSED;
	}
	spin_unlock_irqrestore(&tm.lock, fl);
	return ret;
}
EXPORT_SYMBOL(timer_pause_play);

static bool take_expired(TIMER_ID id)
{
	unsigned long fl;
	bool hit;

	spin_lock_irqsave(&tm.lock, fl);
	hit = tm.expired & BIT(id);
	tm.expired &= ~BIT(id);
	spin_unlock_irqrestore(&tm.lock, fl);
	return hit;
}

/* interrupt mode: sleep for the expiry; otherwise busy-poll the status bit */
ER timer_wait_timeup(TIMER_ID id)
{
	ER ret = check_open(id);

	if (ret)
		return ret;
	if (tm_rd(TMR_INTEN) & BIT(id)) {
		wait_event_idle(tm.wq, take_expired(id) || !(READ_ONCE(tm.used) & BIT(id)));
	} else {
		while (!(tm_rd(TMR_STS) & BIT(id)))
			cpu_relax();
		tm_wr(BIT(id), TMR_STS);
	}
	return E_OK;
}
EXPORT_SYMBOL(timer_wait_timeup);

ER timer_check_timeup(TIMER_ID id, BOOL *p_check)
{
	ER ret = check_open(id);

	if (ret)
		return ret;
	if (!p_check)
		return E_PAR;
	if (tm_rd(TMR_INTEN) & BIT(id))
		*p_check = !!(READ_ONCE(tm.expired) & BIT(id));
	else
		*p_check = !!(tm_rd(TMR_STS) & BIT(id));
	return E_OK;
}
EXPORT_SYMBOL(timer_check_timeup);

ER timer_reload(TIMER_ID id, UINT32 interval)
{
	unsigned long fl;
	ER ret = check_open(id);

	if (ret)
		return ret;
	spin_lock_irqsave(&tm.lock, fl);
	if (!still_open(id)) {
		spin_unlock_irqrestore(&tm.lock, fl);
		return E_SYS;
	}
	if (tm_rd(TMR_RELOAD(id)) & TMR_RELOAD_GO) {
		ret = E_SYS;
	} else {
		tm_wr(interval, TMR_TARGET(id));
		tm_wr(tm_rd(TMR_RELOAD(id)) | TMR_RELOAD_GO, TMR_RELOAD(id));
	}
	spin_unlock_irqrestore(&tm.lock, fl);
	if (ret)
		tmr_err("timer %u: previous reload still pending\n", id);
	return ret;
}
EXPORT_SYMBOL(timer_reload);

void timer_set_config(TIMER_CONFIG_ID id, UINT32 config)
{
	unsigned long fl;
	u32 v;

	if (id != TIMER_CONFIG_ID_DIV1_CLK || !tm.base) {
		tmr_err("unsupported config id %d\n", id);
		return;
	}
	spin_lock_irqsave(&tm.lock, fl);
	v = tm_rd(TMR_CLKCFG) & ~TMR_CLKCFG_DIV1_MASK;
	tm_wr(v | (tmr_div1_for_hz(config) << TMR_CLKCFG_DIV1_SHIFT), TMR_CLKCFG);
	spin_unlock_irqrestore(&tm.lock, fl);
}
EXPORT_SYMBOL(timer_set_config);

UINT32 timer_get_config(TIMER_CONFIG_ID id)
{
	if (id != TIMER_CONFIG_ID_DIV1_CLK || !tm.base)
		return 0;
	return tmr_hz_for_div1((tm_rd(TMR_CLKCFG) & TMR_CLKCFG_DIV1_MASK) >> TMR_CLKCFG_DIV1_SHIFT);
}
EXPORT_SYMBOL(timer_get_config);

TIMER_ID timer_get_sys_timer_id(void)
{
	return TMR_SYS;
}
EXPORT_SYMBOL(timer_get_sys_timer_id);

UINT32 timer_get_current_count(TIMER_ID id)
{
	if (id == TMR_SYS)
		return sys_count();
	if (id >= TMR_NUM || !tm.base)
		return 0;
	return tm_rd(TMR_COUNT(id));
}
EXPORT_SYMBOL(timer_get_current_count);

UINT32 timer_get_target_count(TIMER_ID id)
{
	if (id >= TMR_NUM || !tm.base)
		return 0;
	return tm_rd(TMR_TARGET(id));
}
EXPORT_SYMBOL(timer_get_target_count);

static irqreturn_t tm_isr(int irq, void *data)
{
	u32 pend, thread = 0;
	int id;

	spin_lock(&tm.lock);
	pend = tm_rd(TMR_INTEN) & tm_rd(TMR_STS);
	if (pend) {
		tm_wr(pend, TMR_STS);
		tm.expired |= pend;
		for (id = 1; id < TMR_NUM; id++)
			if ((pend & BIT(id)) && (tm.ch[id].cb || tm.ch[id].auto_close))
				thread |= BIT(id);
		tm.thread_pending |= thread;
	}
	spin_unlock(&tm.lock);

	if (!pend)
		return IRQ_NONE;
	wake_up_all(&tm.wq);
	return thread ? IRQ_WAKE_THREAD : IRQ_HANDLED;
}

/* callbacks, then auto-close */
static irqreturn_t tm_thread(int irq, void *data)
{
	unsigned long fl;
	u32 pend;
	int id;

	spin_lock_irqsave(&tm.lock, fl);
	pend = tm.thread_pending;
	tm.thread_pending = 0;
	spin_unlock_irqrestore(&tm.lock, fl);

	for (id = 1; id < TMR_NUM; id++) {
		TIMER_CB cb;
		bool close;
		u32 gen;

		if (!(pend & BIT(id)))
			continue;
		spin_lock_irqsave(&tm.lock, fl);
		cb = (tm.used & BIT(id)) ? tm.ch[id].cb : NULL;
		close = (tm.used & BIT(id)) && tm.ch[id].auto_close;
		gen = tm.ch[id].gen;
		spin_unlock_irqrestore(&tm.lock, fl);
		if (cb)
			cb(id);
		if (!close)
			continue;
		/* only the open this expiry belongs to: not a later reopen */
		spin_lock_irqsave(&tm.lock, fl);
		if (still_open(id) && tm.ch[id].gen == gen)
			close_locked(id);
		spin_unlock_irqrestore(&tm.lock, fl);
	}
	return IRQ_HANDLED;
}

/* timer 0: leave it alone if the boot loader runs it, else start it */
static void sys_timer_start(void)
{
	unsigned long fl;
	u32 ctrl;

	spin_lock_irqsave(&tm.lock, fl);
	tm.used |= BIT(TMR_SYS);
	tm.ch[TMR_SYS].state = TS_RUNNING;
	ctrl = tm_rd(TMR_CTRL(TMR_SYS));
	if (!(ctrl & TMR_CTRL_EN)) {
		pr_info("nvt_timer: starting the system timer\n");
		tm_wr(BIT(TMR_SYS), TMR_STS);
		tm_wr(tm_rd(TMR_INTEN) & ~BIT(TMR_SYS), TMR_INTEN);
		tm_wr(tm_rd(TMR_CLKCFG) | TMR_CLKCFG_DIV0_EN, TMR_CLKCFG);
		tm_wr(0xffffffff, TMR_TARGET(TMR_SYS));
		ctrl &= ~TMR_CTRL_CLK_DIV1;
		tm_wr(ctrl | TMR_CTRL_FREE_RUN | TMR_CTRL_EN, TMR_CTRL(TMR_SYS));
		wait_en(TMR_SYS, true);
	}
	spin_unlock_irqrestore(&tm.lock, fl);
}

/* ---- hwclock --------------------------------------------------------------- */

static DEFINE_SPINLOCK(hw_lock);
static struct us_ext hw_ext;
static struct timer_list hw_refresh;
static bool hw_ready;

UINT32 hwclock_get_counter(void)
{
	return sys_count();
}
EXPORT_SYMBOL(hwclock_get_counter);

UINT64 hwclock_get_longcounter(void)
{
	unsigned long fl;
	u64 v;

	spin_lock_irqsave(&hw_lock, fl);
	v = us_ext_update(&hw_ext, sys_count());
	spin_unlock_irqrestore(&hw_lock, fl);
	return v;
}
EXPORT_SYMBOL(hwclock_get_longcounter);

UINT64 hwclock_diff_longcounter(UINT64 time_start, UINT64 time_end)
{
	return time_end - time_start;
}
EXPORT_SYMBOL(hwclock_diff_longcounter);

BOOL hwclock_is_longcounter_ready(void)
{
	return READ_ONCE(hw_ready);
}
EXPORT_SYMBOL(hwclock_is_longcounter_ready);

/* the 32-bit counter wraps every 71.58 min: sample it more often than that */
#define HW_REFRESH	(10 * 60 * HZ)

static void hw_refresh_fn(struct timer_list *t)
{
	hwclock_get_longcounter();
	mod_timer(&hw_refresh, jiffies + HW_REFRESH);
}

/* ---- nvt_jiffies ------------------------------------------------------------ */

static DEFINE_SPINLOCK(jif_lock);
static struct nvt_jif jif;

static struct nvt_jif jif_now(void)
{
	struct nvt_jif snap;
	unsigned long fl;

	spin_lock_irqsave(&jif_lock, fl);
	nvt_jif_update(&jif, sys_count());
	snap = jif;
	spin_unlock_irqrestore(&jif_lock, fl);
	return snap;
}

unsigned long get_nvt_jiffies(void)
{
	return (unsigned long)div_u64(jif_now().us, 1000);
}
EXPORT_SYMBOL(get_nvt_jiffies);

unsigned long get_nvt_jiffies_us(void)
{
	return (unsigned long)jif_now().us;
}
EXPORT_SYMBOL(get_nvt_jiffies_us);

UINT64 get_nvt_jiffies_u64(void)
{
	return div_u64(jif_now().us, 1000);
}
EXPORT_SYMBOL(get_nvt_jiffies_u64);

static struct proc_dir_entry *jif_dir;

static int jif_cmd_show(struct seq_file *sf, void *v)
{
	struct nvt_jif j = jif_now();

	seq_printf(sf, "nvt jiffies: 0x%x, HZ = %d\n", (u32)div_u64(j.us, 1000), 1000);
	seq_printf(sf, "reference count: %u\n", j.calls);
	return 0;
}

/* "t": compare nvt_jiffies with the kernel clock over 0.5 s and 5 s */
static ssize_t jif_cmd_write(struct file *file, const char __user *ubuf, size_t len, loff_t *ppos)
{
	static const unsigned int test_ms[] = { 500, 5000 };
	char buf[8];
	int i;

	if (!len || len >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, len))
		return -EFAULT;
	buf[len] = '\0';
	if (strcmp(strim(buf), "t"))
		return -EINVAL;

	for (i = 0; i < ARRAY_SIZE(test_ms); i++) {
		u64 k0, k1, us0, us1;

		k0 = ktime_get_ns();
		us0 = jif_now().us;
		msleep(test_ms[i]);
		us1 = jif_now().us;
		k1 = ktime_get_ns();
		pr_info("nvt_jiffies: %llu us, kernel clock %llu us\n",
			us1 - us0, div_u64(k1 - k0, 1000));
	}
	return len;
}

static int jif_help_show(struct seq_file *sf, void *v)
{
	seq_puts(sf, "=====================================================================\n");
	seq_puts(sf, " Dump nvt_jiffies:\n");
	seq_puts(sf, " cat nvt_jiffies_cmd\n");
	seq_puts(sf, " Test nvt_jiffies accuracy:\n");
	seq_puts(sf, " echo \"t\" > nvt_jiffies_cmd\n");
	seq_puts(sf, "=====================================================================\n");
	return 0;
}

static int jif_cmd_open(struct inode *inode, struct file *file)
{
	return single_open(file, jif_cmd_show, NULL);
}

static int jif_help_open(struct inode *inode, struct file *file)
{
	return single_open(file, jif_help_show, NULL);
}

static const struct proc_ops jif_cmd_fops = {
	.proc_open = jif_cmd_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = jif_cmd_write,
};

static const struct proc_ops jif_help_fops = {
	.proc_open = jif_help_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int jif_proc_init(void)
{
	jif_dir = proc_mkdir("nvt_jiffies", NULL);
	if (!jif_dir)
		return -ENOMEM;
	if (!proc_create("nvt_jiffies_cmd", 0644, jif_dir, &jif_cmd_fops) ||
	    !proc_create("help", 0444, jif_dir, &jif_help_fops)) {
		proc_remove(jif_dir);
		jif_dir = NULL;
		return -ENOMEM;
	}
	return 0;
}

/* ---- platform driver ------------------------------------------------------- */

static int nvt_timer_probe(struct platform_device *pdev)
{
	void __iomem *base;
	int irq, ret;

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	tm.irq = irq;
	WRITE_ONCE(tm.base, base);
	sys_timer_start();

	ret = devm_request_threaded_irq(&pdev->dev, irq, tm_isr, tm_thread, 0, "TIMER_INT", &tm);
	if (ret) {
		dev_err(&pdev->dev, "cannot get IRQ %d: %d\n", irq, ret);
		WRITE_ONCE(tm.base, NULL);
		return ret;
	}
	dev_info(&pdev->dev, "timer block, system timer at %u us\n", sys_count());
	return 0;
}

static int nvt_timer_remove(struct platform_device *pdev)
{
	unsigned long fl;
	int id;

	for (id = 1; id < TMR_NUM; id++)
		timer_close(id);
	devm_free_irq(&pdev->dev, tm.irq, &tm);
	spin_lock_irqsave(&tm.lock, fl);
	tm.used = 0;
	spin_unlock_irqrestore(&tm.lock, fl);
	/* time readers fall back to nvt_get_time() */
	WRITE_ONCE(tm.base, NULL);
	synchronize_rcu();
	return 0;
}

static const struct of_device_id nvt_timer_of_match[] = {
	{ .compatible = "nvt,nvt_timer" },
	{ }
};
MODULE_DEVICE_TABLE(of, nvt_timer_of_match);

static struct platform_driver nvt_timer_driver = {
	.probe = nvt_timer_probe,
	.remove = nvt_timer_remove,
	.driver = {
		.name = "nvt_timer",
		.of_match_table = nvt_timer_of_match,
	},
};

static int __init nvt_drv_sys_init(void)
{
	int ret;

	/* nvt_get_time() maps timer 0 on first use; do it in process context */
	nvt_get_time();
	hwclock_get_longcounter();
	WRITE_ONCE(hw_ready, true);
	timer_setup(&hw_refresh, hw_refresh_fn, 0);
	mod_timer(&hw_refresh, jiffies + HW_REFRESH);

	ret = jif_proc_init();
	if (ret)
		goto err_timer;
	ret = platform_driver_register(&nvt_timer_driver);
	if (ret)
		goto err_proc;
	return 0;

err_proc:
	proc_remove(jif_dir);
err_timer:
	del_timer_sync(&hw_refresh);
	return ret;
}

static void __exit nvt_drv_sys_exit(void)
{
	platform_driver_unregister(&nvt_timer_driver);
	proc_remove(jif_dir);
	del_timer_sync(&hw_refresh);
}

module_init(nvt_drv_sys_init);
module_exit(nvt_drv_sys_exit);

MODULE_DESCRIPTION("NA51103 timer block, hwclock and nvt_jiffies (open replacement for nvt_drv_sys.ko)");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
