// SPDX-License-Identifier: GPL-2.0
/*
 * /proc/videograph/{mode,dumplog,gmlib_setting,gmlib_flow,gmlib_err},
 * /proc/videograph/debug/{affinity,delay_non_preemptive,delay_irq_disabled,
 * thread_realtime_test} and /proc/hdal/{setting,flow,version}.
 * The util_* files (bindfd_all, debug/entity_by_*) are in vg_info.c.
 */
#include <linux/cpumask.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/irqflags.h>
#include <linux/kernel.h>
#include <linux/mm.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <comm/log.h>
#include "log_int.h"

#define LOG_DELAY_MAX_MS	10000

static struct proc_dir_entry *vg_dir, *debug_dir, *hdal_dir;

/* read-only text built at open time */

struct log_text {
	size_t len;
	char data[];
};

typedef size_t (*log_text_fn)(char *buf, size_t size);

static int log_text_open(struct file *file, log_text_fn fn, size_t size)
{
	struct log_text *t = kvmalloc(sizeof(*t) + size, GFP_KERNEL);

	if (!t)
		return -ENOMEM;
	t->len = fn(t->data, size);
	file->private_data = t;
	return 0;
}

static ssize_t log_text_read(struct file *file, char __user *ubuf, size_t count, loff_t *ppos)
{
	struct log_text *t = file->private_data;

	return simple_read_from_buffer(ubuf, count, ppos, t->data, t->len);
}

static int log_text_release(struct inode *inode, struct file *file)
{
	kvfree(file->private_data);
	return 0;
}

/* copy user text, NUL terminated, without a trailing newline */
static int log_get_user_str(char *buf, size_t size, const char __user *ubuf, size_t count)
{
	if (count >= size) {
		pr_err("count %zd > max %zd\n", count, size - 1);
		return -EINVAL;
	}
	if (copy_from_user(buf, ubuf, count))
		return -EFAULT;
	buf[count] = '\0';
	strim(buf);
	return 0;
}

static int log_get_user_int(const char __user *ubuf, size_t count, int *v)
{
	char buf[64];
	int r = log_get_user_str(buf, sizeof(buf), ubuf, count);

	if (r)
		return r;
	return kstrtoint(buf, 0, v) ? -EINVAL : 0;
}

#define LOG_SEQ_OPS(name, show_fn, write_fn) \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return single_open(file, show_fn, NULL); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_lseek = seq_lseek, \
	.proc_write = write_fn, \
	.proc_release = single_release, \
}

/* /proc/videograph/mode */

static int mode_show(struct seq_file *m, void *v)
{
	seq_printf(m, "\nDebug Mode %d (0:storage  1:dump console  2:direct print  3:quick storage)\n",
		   LOG_MODE());
	return 0;
}

static ssize_t mode_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos)
{
	int v, r = log_get_user_int(ubuf, count, &v);

	if (r)
		return r;
	pr_info("Set to Mode %d (-1:disable 0:storage  1:dump console  2:direct print(forever)  3:quick storage\n",
		v);
	WRITE_ONCE(log_mode, v);
	return count;
}
LOG_SEQ_OPS(mode, mode_show, mode_write);

/* /proc/videograph/dumplog: read = write the log now, write = its directory */

static int dumplog_show(struct seq_file *m, void *v)
{
	if (log_dump_now(3, "dumplog")) {
		seq_puts(m, "[LOG]dump buffer already busy write1!\n");
		return 0;
	}
	/* unlike the vendor, return once the file is written */
	wait_event_timeout(lg.done_wq, !test_bit(LOG_ST_BUSY, &lg.state), 10 * HZ);
	return 0;
}

static ssize_t dumplog_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos)
{
	char buf[LOG_DUMP_DIR_LEN + 2];
	int r;

	if (!count || count > LOG_DUMP_DIR_LEN) {
		pr_err("Out-of-range path size count(%zd) max(%d)\n", count, LOG_DUMP_DIR_LEN);
		return -EINVAL;
	}
	r = log_get_user_str(buf, sizeof(buf), ubuf, count);
	if (r)
		return r;
	if (!buf[0])
		return -EINVAL;
	strscpy(lg.dump_dir, buf, sizeof(lg.dump_dir));
	return count;
}
LOG_SEQ_OPS(dumplog, dumplog_show, dumplog_write);

/* rings and texts of the mmap area */

static size_t shm_text(char *buf, size_t size, u32 off, size_t max)
{
	size_t n = strnlen((const char *)lg.shm + off, min(max, size));

	memcpy(buf, (const char *)lg.shm + off, n);
	return n;
}

static size_t shm_ring(char *buf, size_t size, u32 off, u32 cap, const char *name)
{
	int n;

	if (cap > size)
		cap = size;
	n = log_shm_ring_read((const char *)lg.shm + off, cap, buf);
	if (n < 0) {
		const u32 *h = (const u32 *)((const char *)lg.shm + off);

		pr_err("%s: Error proc message behavior offset(%d), msg_len(%d)\n",
		       name, h[2], h[0]);
		return 0;
	}
	return n;
}

static void shm_ring_clear(u32 off, u32 cap)
{
	u32 *h = (u32 *)((char *)lg.shm + off);

	memset((char *)lg.shm + off + LOG_SHM_RING_HDR, 0, cap);
	h[0] = 0;
	h[2] = 0;
}

#define GMLIB_FLOW_CAP	(LOG_SHM_GMLIB_ERR - LOG_SHM_GMLIB_FLOW - LOG_SHM_RING_HDR)
#define GMLIB_ERR_CAP	(LOG_SHM_HDAL_SETTING - LOG_SHM_GMLIB_ERR - LOG_SHM_RING_HDR)
#define HDAL_FLOW_CAP	0x1fff0

static size_t gmlib_setting_text(char *buf, size_t size)
{
	return shm_text(buf, size, LOG_SHM_GMLIB_SETTING, LOG_SHM_GMLIB_FLOW);
}

static size_t gmlib_err_text(char *buf, size_t size)
{
	return shm_ring(buf, size, LOG_SHM_GMLIB_ERR, GMLIB_ERR_CAP, "gmlib_err");
}

static size_t gmlib_flow_text(char *buf, size_t size)
{
	if (lg.gmlib_dbg_mode[0] == '0') {
		pr_info("/proc/videograph/gmlib_flow debug disabled (Usage: echo [0/1] > flow)\n");
		shm_ring_clear(LOG_SHM_GMLIB_FLOW, 0);
		return 0;
	}
	return shm_ring(buf, size, LOG_SHM_GMLIB_FLOW, GMLIB_FLOW_CAP, "gmlib_flow");
}

static const char hdal_setting_usage[] =
	"Usage: echo [module_type] [all | device_id] > setting\n"
	"       module_type: graph, videocap, videoproc, videoout, videodec, videoenc, audiocap, audioenc, audiodec, audioout\n";

static size_t hdal_setting_text(char *buf, size_t size)
{
	size_t n = strlen(hdal_setting_usage);

	memcpy(buf, hdal_setting_usage, n);
	return n + shm_text(buf + n, size - n, LOG_SHM_HDAL_SETTING,
			    LOG_SHM_HDAL_FLOW - LOG_SHM_HDAL_SETTING);
}

static const char flow_rule[] =
	"-------------------------------------------------------------------------\n";
static const char *const flow_usage[] = {
	"   dis: Disable all and clear msg\n",
	"   all: Enable all (show it by 'cat /proc/hdal/flow')\n",
	"   err: Show warnning/error message on the console\n",
	"   module_type: Log HDAL API flow (show it by 'cat /proc/hdal/flow')\n",
	"   Support module_type: videocap, videoproc, videoout, videodec, videoenc, audio, lv, rec\n",
	"                        pb, clearwin, nr, md, crop, trigger, gfx, osg, common, vendor,chkmem\n",
	"                        bs_parser\n",
};

static size_t hdal_flow_text(char *buf, size_t size)
{
	char flags[256];
	size_t n, i;

	n = shm_ring(buf, size, LOG_SHM_HDAL_FLOW, HDAL_FLOW_CAP, "hdal_flow");
	log_flow_describe(lg.hdal_flow_flag, flags, sizeof(flags));
	n += scnprintf(buf + n, size - n, "%shdal flow enable=%s\n"
		       "Usage: echo [dis/err/all/module_type/func_name] > flow)\n", flow_rule, flags);
	for (i = 0; i < ARRAY_SIZE(flow_usage); i++)
		n += scnprintf(buf + n, size - n, "%s", flow_usage[i]);
	n += scnprintf(buf + n, size - n, "%s", flow_rule);
	return n;
}

#define LOG_TEXT_OPS(name, fn, size, write_fn) \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return log_text_open(file, fn, size); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, \
	.proc_read = log_text_read, \
	.proc_lseek = default_llseek, \
	.proc_write = write_fn, \
	.proc_release = log_text_release, \
}

LOG_TEXT_OPS(gmlib_setting, gmlib_setting_text, LOG_SHM_GMLIB_FLOW, NULL);
LOG_TEXT_OPS(gmlib_err, gmlib_err_text, GMLIB_ERR_CAP, NULL);

static ssize_t gmlib_flow_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos)
{
	log_ucb_t cb;

	if (count > sizeof(lg.gmlib_dbg_mode) - 1) {
		pr_err("count %zd > max %zd\n", count, sizeof(lg.gmlib_dbg_mode) - 1);
		return -EINVAL;
	}
	if (copy_from_user(lg.gmlib_dbg_mode, ubuf, count))
		return -EFAULT;
	lg.gmlib_dbg_mode[count] = '\0';
	cb = READ_ONCE(lg.gmlib_flow_cb);
	if (cb)
		cb((unsigned long)lg.gmlib_dbg_mode);
	pr_info("gmlib flow debug enable=%c (Usage: echo [0/1] > flow)\n", lg.gmlib_dbg_mode[0]);
	return count;
}
LOG_TEXT_OPS(gmlib_flow, gmlib_flow_text, GMLIB_FLOW_CAP, gmlib_flow_write);

/* /proc/hdal/setting: write a query, read the user library's answer */

static int hdal_setting_open(struct inode *inode, struct file *file)
{
	log_ucb_t cb = READ_ONCE(lg.hdal_proc_cb);

	if (cb) {
		/* the library answers through the mmap area */
		cb((unsigned long)lg.hdal_cmd);
		msleep(300);
	}
	return log_text_open(file, hdal_setting_text,
			     sizeof(hdal_setting_usage) + LOG_SHM_HDAL_FLOW - LOG_SHM_HDAL_SETTING);
}

static ssize_t hdal_setting_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos)
{
	if (count > sizeof(lg.hdal_cmd) - 1) {
		pr_err("count %zd > max %zd\n", count, sizeof(lg.hdal_cmd) - 1);
		return -EINVAL;
	}
	if (copy_from_user(lg.hdal_cmd, ubuf, count))
		return -EFAULT;
	lg.hdal_cmd[count] = '\0';
	return count;
}

static const struct proc_ops hdal_setting_ops = {
	.proc_open = hdal_setting_open,
	.proc_read = log_text_read,
	.proc_lseek = default_llseek,
	.proc_write = hdal_setting_write,
	.proc_release = log_text_release,
};

/* /proc/hdal/flow */

static ssize_t hdal_flow_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos)
{
	char buf[256], *p = buf, *w, flags[256];
	bool clear = false;
	log_ucb_t cb;
	size_t i;
	int r;

	if (!count) {
		pr_err("count(%zd)\n", count);
		return -EINVAL;
	}
	r = log_get_user_str(buf, sizeof(buf), ubuf, count);
	if (r)
		return r;
	while ((w = strsep(&p, " \t\n"))) {
		if (*w && log_flow_apply(&lg.hdal_flow_flag, w) > 0)
			clear = true;
	}
	if (clear)
		shm_ring_clear(LOG_SHM_HDAL_FLOW, HDAL_FLOW_CAP);
	cb = READ_ONCE(lg.hdal_flow_cb);
	if (cb)
		cb(lg.hdal_flow_flag);
	log_flow_describe(lg.hdal_flow_flag, flags, sizeof(flags));
	pr_info("hdal flow enable=%s\n", flags);
	pr_info("Usage: echo [dis/err/all/module_type] > flow)\n");
	for (i = 0; i < ARRAY_SIZE(flow_usage); i++)
		pr_info("%s", flow_usage[i]);
	return count;
}
LOG_TEXT_OPS(hdal_flow, hdal_flow_text, HDAL_FLOW_CAP + 2048, hdal_flow_write);

/* /proc/hdal/version */

static int hdal_version_show(struct seq_file *m, void *v)
{
	u32 a = lg.hdal_version, b = lg.impl_version;

	seq_printf(m, "HDAL: Version: v%x.%02x.%03x\n", (a >> 20) & 0xf, (a >> 12) & 0xff, a & 0xfff);
	seq_printf(m, "HDAL: IMPL Version: v%x.%02x.%03x\n", (b >> 20) & 0xf, (b >> 12) & 0xff, b & 0xfff);
	return 0;
}
LOG_SEQ_OPS(hdal_version, hdal_version_show, NULL);

/* /proc/videograph/debug/... */

static int affinity_show(struct seq_file *m, void *v)
{
	seq_puts(m, "\necho irq_number cpu_id(0,1,2...) > affinity\n");
	return 0;
}

static ssize_t affinity_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos)
{
	char buf[64];
	unsigned int irq, cpu;
	int r = log_get_user_str(buf, sizeof(buf), ubuf, count);

	if (r)
		return r;
	if (sscanf(buf, "%u %u", &irq, &cpu) != 2 || cpu >= nr_cpu_ids || !cpu_online(cpu))
		return -EINVAL;
	pr_info("Set IRQ %d to CPU%d\n", irq, cpu);
	/* the vendor looked __irq_set_affinity up with kallsyms_lookup_name */
	r = irq_set_affinity_hint(irq, cpumask_of(cpu));
	return r ? r : count;
}
LOG_SEQ_OPS(affinity, affinity_show, affinity_write);

static int delay_np_show(struct seq_file *m, void *v)
{
	seq_puts(m, "Active a delay with non-preemptive:\n    #echo [delay msec] > delay_non_preemptive\n");
	return 0;
}

static ssize_t delay_np_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos)
{
	int ms, r = log_get_user_int(ubuf, count, &ms);

	if (r)
		return r;
	if (ms < 0 || ms > LOG_DELAY_MAX_MS)
		return -EINVAL;
	preempt_disable();
	mdelay(ms);
	preempt_enable();
	return count;
}
LOG_SEQ_OPS(delay_np, delay_np_show, delay_np_write);

static int delay_irq_show(struct seq_file *m, void *v)
{
	seq_puts(m, "Active a delay without ISR:\n    #echo [delay msec] > delay_irq_disabled\n");
	return 0;
}

static ssize_t delay_irq_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos)
{
	unsigned long flags;
	int ms, r = log_get_user_int(ubuf, count, &ms);

	if (r)
		return r;
	if (ms < 0 || ms > LOG_DELAY_MAX_MS)
		return -EINVAL;
	local_irq_save(flags);
	mdelay(ms);
	local_irq_restore(flags);
	return count;
}
LOG_SEQ_OPS(delay_irq, delay_irq_show, delay_irq_write);

static int rt_test_show(struct seq_file *m, void *v)
{
	seq_printf(m, "CPU:%d threshold:%d\n", lg.cpu_state, lg.rt_threshold);
	return 0;
}

static ssize_t rt_test_write(struct file *file, const char __user *ubuf, size_t count, loff_t *ppos)
{
	int v, r = log_get_user_int(ubuf, count, &v);

	if (r)
		return r;
	if (v < 0)
		return -EINVAL;
	WRITE_ONCE(lg.rt_threshold, v);
	pr_info("timeout_threadhold=%d\n", v);
	return count;
}
LOG_SEQ_OPS(rt_test, rt_test_show, rt_test_write);

int log_proc_init(void)
{
	vg_dir = proc_mkdir("videograph", NULL);
	if (!vg_dir)
		return -ENOMEM;
	debug_dir = proc_mkdir("debug", vg_dir);
	hdal_dir = proc_mkdir("hdal", NULL);
	if (!debug_dir || !hdal_dir)
		goto fail;
	if (!proc_create("affinity", 0644, debug_dir, &affinity_ops) ||
	    !proc_create("mode", 0644, vg_dir, &mode_ops) ||
	    !proc_create("dumplog", 0644, vg_dir, &dumplog_ops) ||
	    !proc_create("delay_non_preemptive", 0644, debug_dir, &delay_np_ops) ||
	    !proc_create("delay_irq_disabled", 0644, debug_dir, &delay_irq_ops) ||
	    !proc_create("gmlib_setting", 0444, vg_dir, &gmlib_setting_ops) ||
	    !proc_create("gmlib_flow", 0644, vg_dir, &gmlib_flow_ops) ||
	    !proc_create("gmlib_err", 0444, vg_dir, &gmlib_err_ops) ||
	    !proc_create("setting", 0644, hdal_dir, &hdal_setting_ops) ||
	    !proc_create("flow", 0644, hdal_dir, &hdal_flow_ops) ||
	    !proc_create("version", 0444, hdal_dir, &hdal_version_ops) ||
	    !proc_create("thread_realtime_test", 0644, debug_dir, &rt_test_ops) ||
	    vg_info_init(vg_dir, debug_dir))
		goto fail;
	return 0;
fail:
	log_proc_exit();
	return -ENOMEM;
}

void log_proc_exit(void)
{
	proc_remove(hdal_dir);
	proc_remove(vg_dir);
	hdal_dir = vg_dir = debug_dir = NULL;
}
